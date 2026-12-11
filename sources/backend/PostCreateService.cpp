#include "PostCreateService.h"

#include <algorithm>

#include <QDebug>
#include <QDateTime>
#include <QVersionNumber>
#include <memory>
#include "DraftStore.h"
#include "AttachmentUploadService.h"
#include "PostProps.h"
#include "PostLengthPolicy.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QStringList>
#include <QRegularExpression>
#include <QTimer>
#include <utility>

#include "Backend.h"
#include "NetworkRequest.h"
#include "QByteArrayCreator.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendNewPollData.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendPoll.h"
#include "backend/types/BackendTeam.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include "chat-area/outgoing-post/PollDraftPolicy.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/post/PostForwardPolicy.h"
#include "chat-area/post/PostPermalinkService.h"
#include "backend/types/BackendUser.h"
#include "Storage.h"

namespace Mattermost {
namespace {

bool forwardChannelAvailable(const Storage& storage, const BackendChannel* channel)
{
    return channel && !channel->delete_at && !storage.channelMembershipUnconfirmed(channel->id);
}

bool forwardSourceAvailable(const Storage& storage, const PostCreateService::ForwardSource& source)
{
    const auto* origin = storage.getChannelById(source.channelId);
    return forwardChannelAvailable(storage, origin) && origin->type == source.channelType
        && !source.postId.isEmpty();
}

QString quoteMatterpollArgument(QString value)
{
    value.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

QString buildMatterpollCommand(const QString& trigger, const BackendNewPollData& pollData)
{
    QStringList parts;
    parts.push_back(QLatin1Char('/') + trigger);
    parts.push_back(quoteMatterpollArgument(pollData.question));
    for (const QString& option : pollData.options) {
        parts.push_back(quoteMatterpollArgument(option));
    }

    if (pollData.isAnonymous) {
        parts.push_back(QStringLiteral("--anonymous"));
    }
    if (pollData.isAnonymousCreator) {
        parts.push_back(QStringLiteral("--anonymous-creator"));
    }
    if (pollData.showProgress) {
        parts.push_back(QStringLiteral("--progress"));
    }
    if (pollData.allowAddOptions) {
        parts.push_back(QStringLiteral("--public-add-option"));
    }
    parts.push_back(QStringLiteral("--votes=%1").arg(pollData.maxVotes));
    return parts.join(QLatin1Char(' '));
}

// The service owns acknowledgement even when the initiating widget disappears.
class PollSubmission final : public QObject
{
public:
    PollSubmission(QObject* parent, PostCreateService::ResultCallback callback)
        : QObject(parent), callback_(std::move(callback)) {}
    bool finished = false;
    void finish(bool success)
    {
        if (finished)
            return;
        finished = true;
        auto callback = std::move(callback_);
        deleteLater();
        if (callback)
            callback(success);
    }
private:
    PostCreateService::ResultCallback callback_;
};

bool matchesPoll(const BackendPost& post, const QString& channelId,
                 const BackendNewPollData& data)
{
    if (post.channel_id != channelId || post.root_id != data.rootId
        || !post.poll || post.poll->title != data.question
        || post.poll->options.size() < data.options.size())
        return false;
    for (int i = 0; i < data.options.size(); ++i) {
        const QString expected = data.options.at(i)
            + (data.showProgress ? QStringLiteral(" (0)") : QString());
        if (post.poll->options.at(i).name != expected)
            return false;
    }
    return true;
}

} // namespace

PostCreateService& PostCreateService::instance(Backend& backend)
{
    return backend.postCreator();
}

PostCreateService::PostCreateService(Backend& sourceBackend)
    : QObject(&sourceBackend)
    , backend(sourceBackend)
    , httpConnector(sourceBackend.httpTransport())
{
    // One server-owned summary serves every composer in this session.
    connect(&backend, &Backend::scheduledPostsChanged, this, [this] {
        ++scheduledSummaryGeneration_;
        scheduledSummaryLoaded_ = false;
        if (scheduledSummaryWanted_) ensureScheduledSummary();
    });
    connect(&backend, &Backend::scheduledPostsAvailabilityChanged, this, [this] {
        ++scheduledSummaryGeneration_;
        scheduledSummaryLoaded_ = false;
        if (!scheduledAvailable_) {
            scheduledCounts_.clear();
            emit backend.scheduledSummaryChanged();
        } else if (scheduledSummaryWanted_) {
            ensureScheduledSummary();
        }
    });
    connect(&backend, &Backend::onAllTeamChannelsPopulated, this, [this] {
        if (scheduledSummaryWanted_ && !scheduledSummaryLoaded_)
            ensureScheduledSummary();
    });
    // Backend already forwards errors from the shared network transport.
    connect(&backend, &Backend::sessionEnding, this, [this] {
        ++scheduledAvailabilityGeneration_;
        scheduledSummaryWanted_ = false;
        ++scheduledSummaryGeneration_;
        scheduledSummaryLoaded_ = false;
        scheduledCounts_.clear();
        const bool hadSchedules = !activeSchedules_.isEmpty();
        activeSchedules_.clear();
        if (hadSchedules)
            emit backend.schedulingDraftChanged();
        if (scheduledAvailable_) {
            scheduledAvailable_ = false;
            emit backend.scheduledPostsAvailabilityChanged();
        }
    });
}

void PostCreateService::remindPost(const QString& postId, qint64 targetSeconds,
                                   MutationCallback callback)
{
    const auto* user = backend.getStorage().loginUser;
    if (!backend.loggedIn() || !user || postId.isEmpty()
        || targetSeconds <= QDateTime::currentSecsSinceEpoch()) {
        if (callback) callback(false, QObject::tr("Invalid reminder time or disconnected account."));
        return;
    }
    NetworkRequest request(backend.networkSession(),
        QStringLiteral("users/%1/posts/%2/reminder").arg(user->id, postId));
    const QJsonObject payload{{QStringLiteral("target_time"), double(targetSeconds)}};
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [callback = std::move(callback)](QVariant status, QByteArray response, const QNetworkReply& reply) {
            const int code = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = status.toInt() == QNetworkReply::NoError && code >= 200 && code < 300;
            QString error;
            if (!ok) {
                error = QJsonDocument::fromJson(response).object().value(QStringLiteral("message")).toString();
                if (error.isEmpty()) error = QObject::tr("Could not set reminder: %1").arg(reply.errorString());
            }
            if (callback) callback(ok, error);
        }));
}

namespace {
bool httpOk(const QNetworkReply& reply)
{
    const int code = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return reply.error() == QNetworkReply::NoError && code >= 200 && code < 300;
}
QString mutationError(const QJsonObject& response, const QNetworkReply& reply)
{
    const auto message = response.value(QStringLiteral("message")).toString();
    return message.isEmpty() ? reply.errorString() : message;
}
bool advertisedTrue(const QJsonObject& object, const QString& key)
{
    const auto value = object.value(key);
    return value.toBool() || value.toString() == QLatin1String("true");
}
}

void PostCreateService::applyScheduledConfig(const QJsonObject& config)
{
    const auto generation = ++scheduledAvailabilityGeneration_;
    const QPointer<PostCreateService> guard(this);
    const auto apply = [guard, generation](bool available) {
        if (!guard || generation != guard->scheduledAvailabilityGeneration_ || guard->scheduledAvailable_ == available)
            return;
        guard->scheduledAvailable_ = available;
        emit guard->backend.scheduledPostsAvailabilityChanged();
    };
    if (!backend.loggedIn() || backend.networkSession().retired()
        || !advertisedTrue(config, QStringLiteral("ScheduledPosts"))) {
        apply(false);
        return;
    }
    NetworkRequest license(backend.networkSession(), QStringLiteral("license/client?format=old"));
    httpConnector.get(license, HttpResponseCallback([apply](const QJsonDocument& doc, const QNetworkReply& reply) {
        apply(httpOk(reply) && advertisedTrue(doc.object(), QStringLiteral("IsLicensed")));
    }));
}

void PostCreateService::schedulePost(BackendChannel& channel, const DraftEntry& draft,
    const QList<PendingAttachment>& attachments, qint64 targetMillis, const QJsonObject& metadata,
    MutationCallback callback)
{
    if (!scheduledAvailable_ || !backend.loggedIn() || backend.networkSession().retired()
        || &channel.storage != &backend.getStorage() || draft.channelId != channel.id
        || targetMillis <= QDateTime::currentMSecsSinceEpoch()
        || (draft.message.trimmed().isEmpty() && attachments.isEmpty())
        || draft.message.trimmed().startsWith(QLatin1Char('/'))) {
        if (callback) callback(false, QObject::tr("Scheduling is unavailable for this message or time."));
        return;
    }
    const QString key = draft.key();
    if (activeSchedules_.contains(key)) {
        if (callback) callback(false, QObject::tr("Scheduling is already in progress."));
        return;
    }
    activeSchedules_.insert(key);
    const QPointer<PostCreateService> self(this);
    // Keep the key locked until the acknowledgement has consumed the exact
    // draft. A synchronous draft observer must not admit a duplicate send.
    const MutationCallback complete = [self, key, callback = std::move(callback)](bool success, const QString& error) {
        if (callback) callback(success, error);
        if (self && self->activeSchedules_.remove(key))
            emit self->backend.schedulingDraftChanged();
    };
    QString message = draft.message;
    QJsonObject props;
    if (!draft.replyToPostId.isEmpty()) {
        props.insert(PostProps::ReplyToPostId, draft.replyToPostId);
        if (const auto* quoted = channel.postIdToPost.value(draft.replyToPostId, nullptr))
            message.prepend(QuotedReplyFormat::buildFallback(quoted->id, quoted->getDisplayAuthorName(),
                                                           quoted->message, !quoted->files.empty()));
    }
    const QPointer<PostCreateService> guard(this);
    const QString channelId = channel.id, rootId = draft.rootId;
    auto& uploads = backend.attachmentUploads();
    QSet<QString> existingUploads;
    for (const auto& item : attachments)
        if (!item.uploadId.isEmpty()) existingUploads.insert(item.uploadId);
    // Queue the presentation notification: admission must not be interrupted
    // by a synchronous observer switching accounts or destroying its editor.
    QTimer::singleShot(0, this, [self] {
        if (self) emit self->backend.schedulingDraftChanged();
    });
    uploads.resolveBatch(channel, attachments, *this,
        [guard, channelId, rootId, targetMillis, message, props, metadata, existingUploads,
         callback = complete](QList<PendingAttachment> resolved, QString error) mutable {
        if (!guard) return;
        QList<QString> ids;
        for (const auto& item : resolved) {
            if (!existingUploads.contains(item.uploadId))
                guard->backend.attachmentUploads().release(item.uploadId);
            if (item.fileId.isEmpty() && error.isEmpty())
                error = QObject::tr("Attachment upload failed.");
            ids.append(item.fileId);
        }
        QString wire;
        if (error.isEmpty() && !LocalAttachmentMarkdown::resolveForDelivery(message, ids, wire, error)) {
            if (error.isEmpty()) error = QObject::tr("Invalid attachment reference.");
        }
        if (error.isEmpty())
            error = PostLengthPolicy::deliveryError(wire, guard->backend.getStorage().maxPostSize());
        if (error.isEmpty() && targetMillis <= QDateTime::currentMSecsSinceEpoch())
            error = QObject::tr("The scheduled time has passed.");
        if (!error.isEmpty()) {
            if (callback) callback(false, error);
            return;
        }
        QJsonArray files;
        for (const auto& id : ids) files.append(id);
        QJsonObject json{{QStringLiteral("channel_id"), channelId}, {QStringLiteral("root_id"), rootId},
                         {QStringLiteral("message"), wire}, {QStringLiteral("file_ids"), files},
                         {QStringLiteral("props"), props}, {QStringLiteral("scheduled_at"), double(targetMillis)}};
        if (rootId.isEmpty() && !metadata.isEmpty()) {
            json.insert(QStringLiteral("metadata"), metadata);
            // ScheduledPost embeds Draft, which stores priority separately.
            if (metadata.value(QStringLiteral("priority")).isObject()) {
                auto priority = metadata.value(QStringLiteral("priority")).toObject();
                if (!priority.contains(QStringLiteral("persistent_notifications")))
                    priority.insert(QStringLiteral("persistent_notifications"), false);
                json.insert(QStringLiteral("priority"), priority);
            }
        }
        NetworkRequest request(guard->backend.networkSession(), QStringLiteral("posts/schedule"));
        guard->httpConnector.post(request, QByteArrayCreator(json), HttpResponseCallback(
            [guard, callback = std::move(callback)](const QJsonDocument& doc, const QNetworkReply& reply) {
                const bool ok = guard && httpOk(reply) && !doc.object().value(QStringLiteral("id")).toString().isEmpty();
                if (ok) emit guard->backend.scheduledPostsChanged();
                if (callback) callback(ok, ok ? QString() : QObject::tr("Scheduling not confirmed. Check Scheduled before retrying. %1")
                                      .arg(mutationError(doc.object(), reply)));
            }));
    });
}

int PostCreateService::scheduledCount(const QString& channelId, const QString& rootId) const
{
    if (!scheduledAvailable_ || channelId.isEmpty()) return 0;
    return scheduledCounts_.value(channelId + QLatin1Char('/') + rootId);
}

void PostCreateService::ensureScheduledSummary()
{
    scheduledSummaryWanted_ = true;
    if (!scheduledAvailable_ || scheduledSummaryLoaded_ || scheduledSummaryFetching_
        || backend.networkSession().retired()) return;
    scheduledSummaryFetching_ = true;
    const auto generation = scheduledSummaryGeneration_;
    const QPointer<PostCreateService> guard(this);
    retrieveScheduledPosts([guard, generation](const QJsonArray& rows, const QString& error) {
        if (!guard) return;
        guard->scheduledSummaryFetching_ = false;
        if (generation != guard->scheduledSummaryGeneration_) {
            if (guard->scheduledSummaryWanted_) guard->ensureScheduledSummary();
            return;
        }
        QHash<QString, int> counts;
        // Partial results must not be mistaken for a complete server snapshot.
        if (error.isEmpty()) {
            for (const auto& value : rows) {
                const auto post = value.toObject();
                const auto channel = post.value(QStringLiteral("channel_id")).toString();
                const auto root = post.value(QStringLiteral("root_id")).toString();
                if (channel.isEmpty()) continue;
                ++counts[channel + QLatin1Char('/')];
                if (!root.isEmpty()) ++counts[channel + QLatin1Char('/') + root];
            }
        }
        guard->scheduledSummaryLoaded_ = error.isEmpty();
        if (guard->scheduledCounts_ != counts) {
            guard->scheduledCounts_ = std::move(counts);
            emit guard->backend.scheduledSummaryChanged();
        }
    });
}

void PostCreateService::retrieveScheduledPosts(ScheduledListCallback callback)
{
    if (!callback) return;
    if (!scheduledAvailable_) {
        callback({}, QObject::tr("Scheduled messages are not available."));
        return;
    }
    QStringList teams;
    for (const auto& item : backend.getStorage().teams)
        if (!item.second.delete_at) teams.append(item.first);
    if (teams.isEmpty()) {
        callback({}, QObject::tr("No team is available for scheduled message retrieval."));
        return;
    }
    struct Fetch {
        int remaining = 0;
        QHash<QString, QJsonObject> rows;
        QString error;
        ScheduledListCallback callback;
    };
    auto state = std::make_shared<Fetch>();
    state->remaining = teams.size();
    state->callback = std::move(callback);
    for (int i = 0; i < teams.size(); ++i) {
        NetworkRequest request(backend.networkSession(), QStringLiteral("posts/scheduled/team/%1?includeDirectChannels=%2")
                               .arg(teams.at(i), i == 0 ? QStringLiteral("true") : QStringLiteral("false")));
        httpConnector.get(request, HttpResponseCallback([state](const QJsonDocument& doc, const QNetworkReply& reply) {
            if (!httpOk(reply) || !doc.isObject()) {
                if (state->error.isEmpty()) state->error = mutationError(doc.object(), reply);
            } else {
                const auto buckets = doc.object();
                for (auto it = buckets.begin(); it != buckets.end(); ++it)
                    for (const auto& item : it.value().toArray()) {
                        const auto post = item.toObject();
                        const auto id = post.value(QStringLiteral("id")).toString();
                        if (!id.isEmpty()) state->rows.insert(id, post);
                    }
            }
            if (--state->remaining) return;
            auto rows = state->rows.values();
            std::sort(rows.begin(), rows.end(), [](const QJsonObject& a, const QJsonObject& b) {
                const auto time = [](const QJsonObject& p) { return p.value(QStringLiteral("scheduled_at")).toDouble(); };
                return time(a) == time(b) ? a.value(QStringLiteral("id")).toString() < b.value(QStringLiteral("id")).toString() : time(a) < time(b);
            });
            QJsonArray result;
            for (const auto& row : rows) result.append(row);
            state->callback(result, state->error);
        }));
    }
}

void PostCreateService::updateScheduledPost(QJsonObject post, const QString& message, qint64 targetMillis,
                                            MutationCallback callback)
{
    const auto id = post.value(QStringLiteral("id")).toString();
    if (!scheduledAvailable_ || id.isEmpty() || targetMillis <= QDateTime::currentMSecsSinceEpoch()
        || message.trimmed().startsWith(QLatin1Char('/'))
        || (message.trimmed().isEmpty() && post.value(QStringLiteral("file_ids")).toArray().isEmpty())) {
        if (callback) callback(false, QObject::tr("Invalid scheduled message or time."));
        return;
    }
    const auto lengthError = PostLengthPolicy::deliveryError(message, backend.getStorage().maxPostSize());
    if (!lengthError.isEmpty()) {
        if (callback) callback(false, lengthError);
        return;
    }
    post.insert(QStringLiteral("message"), message);
    post.insert(QStringLiteral("scheduled_at"), double(targetMillis));
    NetworkRequest request(backend.networkSession(), QStringLiteral("posts/schedule/") + id);
    const QPointer<PostCreateService> guard(this);
    httpConnector.put(request, QByteArrayCreator(post), HttpResponseCallback(
        [guard, id, callback = std::move(callback)](const QJsonDocument& doc, const QNetworkReply& reply) {
            const bool ok = guard && httpOk(reply) && doc.object().value(QStringLiteral("id")).toString() == id;
            if (ok) emit guard->backend.scheduledPostsChanged();
            if (callback) callback(ok, ok ? QString() : mutationError(doc.object(), reply));
        }));
}

void PostCreateService::sendScheduledPostNow(const QJsonObject& post, const QString& message,
                                              MutationCallback callback)
{
    const auto id = post.value(QStringLiteral("id")).toString();
    const auto channelId = post.value(QStringLiteral("channel_id")).toString();
    const auto root = post.value(QStringLiteral("root_id")).toString();
    auto* channel = backend.getStorage().getChannelById(channelId);
    const auto* user = backend.getStorage().loginUser;
    const auto repeat = post.value(QStringLiteral("repeat_type")).toString();
    const auto type = post.value(QStringLiteral("type")).toString();
    const auto files = post.value(QStringLiteral("file_ids")).toArray();
    if (!scheduledAvailable_ || !backend.loggedIn() || !channel || !user
        || channel->delete_at || id.isEmpty()
        || post.value(QStringLiteral("user_id")).toString() != user->id
        || backend.getStorage().channelMembershipUnconfirmed(channelId)
        || (!repeat.isEmpty() && repeat != QLatin1String("none")) || !type.isEmpty()
        || (message.trimmed().isEmpty() && files.isEmpty())
        || message.trimmed().startsWith(QLatin1Char('/'))) {
        if (callback) callback(false, QObject::tr("This scheduled message cannot be sent now."));
        return;
    }
    if (scheduledImmediateAttempts_.contains(id)) {
        if (callback) callback(false, QObject::tr("An immediate send was already attempted. Check the conversation and cancel the schedule if necessary."));
        return;
    }
    // The upstream webapp also creates the ordinary post first, then deletes
    // the schedule. There is no atomic endpoint. Never blindly repeat a
    // creation after an uncertain result or after a failed schedule deletion.
    scheduledImmediateAttempts_.insert(id);
    QList<QString> fileIds;
    for (const auto& file : files) fileIds.append(file.toString());
    QJsonObject metadata;
    const auto priority = post.value(QStringLiteral("priority")).toObject();
    if (!priority.isEmpty()) metadata.insert(QStringLiteral("priority"), priority);
    const QPointer<PostCreateService> guard(this);
    createPostDetailed(*channel, message, fileIds, root,
        post.value(QStringLiteral("props")).toObject(), QStringLiteral("scheduled-now-") + id,
        [guard, id, callback = std::move(callback)](CreatePostResult result) {
            if (!guard) return;
            if (!result.success()) {
                const bool definitiveRejection = result.localRejection || (result.httpStatus >= 400 && result.httpStatus < 500
                    && result.httpStatus != 408 && result.httpStatus != 429);
                if (definitiveRejection) guard->scheduledImmediateAttempts_.remove(id);
                if (callback) callback(false, definitiveRejection
                    ? result.errorText : QObject::tr("Immediate delivery not confirmed. Check the conversation and scheduled messages before retrying."));
                return;
            }
            guard->deleteScheduledPost(id, [guard, callback](bool deleted, const QString& error) {
                if (!guard) return;
                if (callback) callback(true, deleted ? QString()
                    : QObject::tr("Message sent, but the schedule could not be deleted. Cancel it to avoid duplicate delivery. %1").arg(error));
            });
        }, metadata);
}

void PostCreateService::deleteScheduledPost(const QString& id, MutationCallback callback)
{
    if (!scheduledAvailable_ || id.isEmpty()) {
        if (callback) callback(false, QObject::tr("Scheduled message is unavailable."));
        return;
    }
    NetworkRequest request(backend.networkSession(), QStringLiteral("posts/schedule/") + id);
    const QPointer<PostCreateService> guard(this);
    httpConnector.del(request, QByteArrayCreator(QJsonObject{}), HttpResponseCallback(
        [guard, callback = std::move(callback)](const QJsonDocument& doc, const QNetworkReply& reply) {
            const bool ok = guard && httpOk(reply);
            if (ok) emit guard->backend.scheduledPostsChanged();
            if (callback) callback(ok, ok ? QString() : mutationError(doc.object(), reply));
        }));
}

void PostCreateService::createPost(BackendChannel& channel,
                                   const QString& message,
                                   const QList<QString>& attachments,
                                   const QString& rootId,
                                   const QJsonObject& props,
                                   const QString& pendingPostId,
                                   PostCallback callback)
{
    createPostDetailed(
        channel, message, attachments, rootId, props, pendingPostId,
        [callback = std::move(callback)](CreatePostResult result) mutable {
            if (callback) {
                callback(result.post);
            }
        });
}

void PostCreateService::createPostDetailed(
    BackendChannel& channel,
    const QString& message,
    const QList<QString>& attachments,
    const QString& rootId,
    const QJsonObject& props,
    const QString& pendingPostId,
    CreatePostCallback callback,
    const QJsonObject& metadata)
{
    QString wireMessage;
    QString localReferenceError;
    const bool resolved = LocalAttachmentMarkdown::resolveForDelivery(
        message, attachments, wireMessage, localReferenceError);
    if (resolved)
        localReferenceError = PostLengthPolicy::deliveryError(wireMessage, backend.getStorage().maxPostSize());
    if (!resolved || !localReferenceError.isEmpty()) {
        CreatePostResult result;
        result.localRejection = true;
        result.errorText = localReferenceError;
        if (callback) {
            callback(std::move(result));
        }
        return;
    }

    QJsonArray files;
    for (const QString& id : attachments) {
        if (!id.isEmpty()) {
            files.push_back(id);
        }
    }

    QJsonObject json;
    json.insert(QStringLiteral("channel_id"), channel.id);
    json.insert(QStringLiteral("message"), wireMessage);
    if (!props.isEmpty()) {
        json.insert(QStringLiteral("props"), props);
    }
    if (!metadata.isEmpty()) {
        json.insert(QStringLiteral("metadata"), metadata);
    }
    if (!files.isEmpty()) {
        json.insert(QStringLiteral("file_ids"), files);
    }
    if (!rootId.isEmpty()) {
        json.insert(QStringLiteral("root_id"), rootId);
    }
    if (!pendingPostId.isEmpty()) {
        json.insert(QStringLiteral("pending_post_id"), pendingPostId);
    }

    QPointer<PostCreateService> guard(this);
    NetworkRequest request(backend.networkSession(), QStringLiteral("posts"));
    const QByteArrayCreator payload(json);
    httpConnector.post(
        request, payload,
        HttpResponseCallback(
            [guard, callback = std::move(callback)](
                QVariant status,
                QByteArray response,
                const QNetworkReply& reply) mutable {
        CreatePostResult result;
        result.networkError = static_cast<QNetworkReply::NetworkError>(
            status.toInt());
        result.httpStatus = reply.attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.errorText = reply.errorString();

        QJsonParseError parseError;
        const QJsonDocument document =
            QJsonDocument::fromJson(response, &parseError);
        if (guard
            && result.networkError == QNetworkReply::NoError
            && result.httpStatus >= 200 && result.httpStatus < 300
            && parseError.error == QJsonParseError::NoError
            && document.isObject()) {
            result.post = guard->ingestCreatedPost(document.object());
        }

        if (callback) {
            callback(std::move(result));
        }
    }));
}

void PostCreateService::editPost(const QString& postId,
                                 const QString& message,
                                 const QList<QString>& attachments,
                                 PostCallback callback)
{
    QString wireMessage;
    QString localReferenceError;
    const bool resolved = LocalAttachmentMarkdown::resolveForDelivery(
        message, attachments, wireMessage, localReferenceError);
    if (resolved)
        localReferenceError = PostLengthPolicy::deliveryError(wireMessage, backend.getStorage().maxPostSize());
    if (!resolved || !localReferenceError.isEmpty()) {
        qWarning().noquote() << "Cannot edit post:" << localReferenceError;
        if (callback) {
            callback(nullptr);
        }
        return;
    }

    QJsonArray files;
    for (const QString& id : attachments) {
        if (!id.isEmpty()) {
            files.push_back(id);
        }
    }

    QJsonObject json;
    json.insert(QStringLiteral("message"), wireMessage);
    if (!files.isEmpty()) {
        json.insert(QStringLiteral("file_ids"), files);
    }

    QPointer<PostCreateService> guard(this);
    NetworkRequest request(backend.networkSession(), QStringLiteral("posts/") + postId + QStringLiteral("/patch"));
    const QByteArrayCreator payload(json);
    httpConnector.put(request, payload, HttpResponseCallback(
        [guard, callback = std::move(callback)](QVariant status,
                                                const QJsonDocument& doc) mutable {
            BackendPost* post = nullptr;
            if (guard && status.toInt() == QNetworkReply::NoError && doc.isObject()) {
                post = guard->ingestEditedPost(doc.object());
            }
            if (callback) {
                callback(post);
            }
        }));
}

PostCreateService::EditRequest PostCreateService::captureEdit(
    const BackendPost& post, const QString& editorText)
{
    EditRequest request{post.id, QuotedReplyFormat::fallbackPrefix(post.message) + editorText, {}};
    for (const auto& file : post.files)
        if (!file.id.isEmpty())
            request.fileIds.append(file.id);
    return request;
}

bool PostCreateService::EditRequest::appendFiles(const QList<QString>& added, QString& error)
{
    QString resolved;
    if (!LocalAttachmentMarkdown::resolveForDelivery(wireMessage, added, resolved, error))
        return false;
    wireMessage = std::move(resolved);
    fileIds.append(added);
    return true;
}

void PostCreateService::editPost(const EditRequest& request, PostCallback callback)
{
    editPost(request.postId, request.wireMessage, request.fileIds, std::move(callback));
}

void PostCreateService::editPost(const BackendPost& post, const QString& message,
                                 const QList<QString>& attachments, PostCallback callback)
{
    auto request = captureEdit(post, message);
    request.fileIds = attachments;
    editPost(request, std::move(callback));
}

PostCreateService::ForwardSource PostCreateService::forwardSource(
    const BackendPost& post, const QString& teamContextId)
{
    ForwardSource source;
    source.channelId = post.channel_id;
    source.postId = post.id;
    source.message = post.message;
    source.authorId = post.user_id;
    source.hasAttachments = !post.files.empty();
    auto& storage = backend.getStorage();
    const auto* channel = storage.getChannelById(post.channel_id);
    source.channelType = channel ? channel->type : BackendChannel::unknown;
    source.teamId = channel && channel->team ? channel->team->id : QString();
    const auto* context = storage.getTeamById(teamContextId);
    source.executionTeamId = context ? context->id : QString();
    source.teamSlug = PostPermalinkService::teamSlugForPost(backend, post, teamContextId);
    return source;
}

void PostCreateService::forwardPost(const ForwardSource& source, const QString& targetChannelId,
    const QString& newDirectUserId, const QString& comment, bool usePermalink,
    ForwardCallback callback)
{
    if (!callback) {
        return;
    }
    const auto& storage = backend.getStorage();
    const auto* user = newDirectUserId.isEmpty() ? nullptr : storage.getUserById(newDirectUserId);
    const bool targetAvailable = newDirectUserId.isEmpty()
        ? forwardChannelAvailable(storage, storage.getChannelById(targetChannelId))
            && canForwardPostTo(source.channelType, source.channelId, targetChannelId)
        : source.channelType == BackendChannel::publicChannel && user && !user->delete_at;
    if (backend.networkSession().retired() || !forwardSourceAvailable(storage, source) || !targetAvailable) {
        callback({}, tr("The source or destination conversation is no longer available."));
        return;
    }
    if (!usePermalink) {
        if (source.hasAttachments) {
            callback({}, tr("This message has attachments. Standalone forwarding requires copying files; "
                            "enable permalink forwarding in Settings to forward it."));
            return;
        }
        if (source.message.isEmpty() || source.authorId.isEmpty()) {
            callback({}, tr("The source message or original author is unavailable."));
            return;
        }
        deliverForward(source, targetChannelId, newDirectUserId, comment, false, {}, std::move(callback));
        return;
    }
    const QPointer<PostCreateService> guard(this);
    PostPermalinkService::instance(backend).resolve(source.postId, source.teamSlug, true,
        [guard, source, targetChannelId, newDirectUserId, comment, callback = std::move(callback)](
            const QString& link, const QString& error) mutable {
            if (!guard || guard->backend.networkSession().retired()) {
                return;
            }
            if (link.isEmpty()) {
                callback({}, error + PostCreateService::tr(" No message was sent."));
                return;
            }
            guard->deliverForward(source, targetChannelId, newDirectUserId, comment, true,
                                  link, std::move(callback));
        });
}

void PostCreateService::deliverForward(const ForwardSource& source, const QString& targetChannelId,
    const QString& newDirectUserId, const QString& comment, bool usePermalink,
    const QString& permalink, ForwardCallback callback)
{
    if (backend.networkSession().retired()) {
        return;
    }
    if (newDirectUserId.isEmpty()) {
        sendForward(source, targetChannelId, comment, usePermalink, permalink, std::move(callback));
        return;
    }
    if (!forwardSourceAvailable(backend.getStorage(), source)
        || source.channelType != BackendChannel::publicChannel) {
        callback({}, tr("The source conversation is no longer available."));
        return;
    }
    const auto* user = backend.getStorage().getUserById(newDirectUserId);
    if (!user || user->delete_at) {
        callback({}, tr("The selected user is no longer available."));
        return;
    }
    if (auto* existing = backend.getStorage().getDirectChannelByUserId(newDirectUserId)) {
        sendForward(source, existing->id, comment, usePermalink, permalink, std::move(callback));
        return;
    }
    const QPointer<PostCreateService> guard(this);
    backend.createDirectChannelDetailed(*user,
        [guard, source, comment, usePermalink, permalink, callback = std::move(callback)](
            BackendChannel* channel, const QString& error) mutable {
            if (!guard || guard->backend.networkSession().retired()) {
                return;
            }
            if (!channel) {
                callback({}, error.isEmpty() ? PostCreateService::tr("Cannot create direct conversation.") : error);
                return;
            }
            guard->sendForward(source, channel->id, comment, usePermalink, permalink, std::move(callback));
        });
}

void PostCreateService::sendForward(const ForwardSource& source, const QString& targetChannelId,
    const QString& comment, bool usePermalink, const QString& permalink, ForwardCallback callback)
{
    if (backend.networkSession().retired()) {
        return;
    }
    auto& storage = backend.getStorage();
    auto* target = storage.getChannelById(targetChannelId);
    if (!forwardSourceAvailable(storage, source) || !forwardChannelAvailable(storage, target)
        || !canForwardPostTo(source.channelType, source.channelId, targetChannelId)) {
        callback({}, tr("The destination conversation is no longer available."));
        return;
    }
    const QString message = usePermalink
        ? forwardedPostText(comment, permalink) : forwardedCopyText(comment, source.message);
    QJsonObject props;
    if (!usePermalink) {
        const QString teamId = !source.executionTeamId.isEmpty() ? source.executionTeamId
            : target->team ? target->team->id : source.teamId;
        props = forwardedCopyProps(source.postId, source.authorId, teamId);
    }
    const QPointer<PostCreateService> guard(this);
    createPostDetailed(*target, message, {}, {}, props, {},
        [guard, targetChannelId, callback = std::move(callback)](CreatePostResult result) {
            if (!guard || guard->backend.networkSession().retired()) {
                return;
            }
            if (result.success()) {
                callback(targetChannelId, {});
            } else {
                callback({}, result.errorText.isEmpty()
                    ? PostCreateService::tr("The server could not forward this message (HTTP %1).")
                          .arg(result.httpStatus) : result.errorText);
            }
        });
}

BackendNewPollData PostCreateService::parsePollCommand(
    const QString& command, const QString& rootId, const QString& teamId)
{
    BackendNewPollData data;
    data.rootId = rootId;
    data.commandTeamId = teamId;
    int position = 5;
    // Preserve the existing quoted question/options syntax. Flags are parsed
    // outside the quoted arguments, never from the question itself.
    while (true) {
        const int first = command.indexOf(QLatin1Char('"'), position);
        const int last = first < 0 ? -1 : command.indexOf(QLatin1Char('"'), first + 1);
        if (first < 0 || last < 0)
            break;
        const QString argument = command.mid(first + 1, last - first - 1);
        position = last + 1;
        if (argument.isEmpty())
            break;
        if (data.question.isEmpty())
            data.question = argument;
        else
            data.options.push_back(argument);
    }
    const QString flags = command.mid(position);
    const auto hasFlag = [&flags](const QString& flag) {
        return QRegularExpression(QStringLiteral("(?:^|\\s)--%1(?:\\s|$)")
            .arg(QRegularExpression::escape(flag))).match(flags).hasMatch();
    };
    data.isAnonymous = hasFlag(QStringLiteral("anonymous"));
    data.isAnonymousCreator = hasFlag(QStringLiteral("anonymous-creator"));
    data.showProgress = hasFlag(QStringLiteral("progress"));
    data.allowAddOptions = hasFlag(QStringLiteral("public-add-option"));
    const auto votes = QRegularExpression(QStringLiteral("(?:^|\\s)--votes=(\\d+)(?:\\s|$)")).match(flags);
    if (votes.hasMatch())
        data.maxVotes = votes.captured(1).toInt();
    return data;
}

void PostCreateService::submitPoll(BackendChannel& channel,
                                   const BackendNewPollData& pollData,
                                   ResultCallback callback)
{
    const QString channelId = channel.id;
    QString teamId = channel.team ? channel.team->id : pollData.commandTeamId;
    const QString key = channelId + QLatin1Char('/') + pollData.rootId;
    if (&channel.storage != &backend.getStorage() || channelId.isEmpty()
        || teamId.isEmpty() || !pollDraftError(pollData).isEmpty()
        || activePolls_.contains(key)) {
        if (callback)
            callback(false);
        return;
    }

    // Matterpoll has no pending_post_id. Serialize submissions in one thread
    // so two local requests cannot consume the same matching bot post.
    activePolls_.insert(key);
    auto* operation = new PollSubmission(this,
        [this, key, callback = std::move(callback)](bool success) mutable {
            activePolls_.remove(key);
            if (callback)
                callback(success);
        });
    QPointer<PollSubmission> pending(operation);
    QPointer<BackendChannel> channelGuard(&channel);
    connect(&backend, &Backend::sessionEnding, operation, [pending] {
        if (pending)
            pending->finish(false);
    });
    connect(&channel, &QObject::destroyed, operation, [pending] {
        if (pending)
            pending->finish(false);
    });
    QTimer::singleShot(60000, operation, [pending] {
        if (pending)
            pending->finish(false);
    });
    NetworkRequest configurationRequest(backend.networkSession(), NetworkRequest::matterpoll,
                                        QStringLiteral("configuration"));
    httpConnector.get(configurationRequest, HttpResponseCallback(
        [this, pending, channelGuard, channelId, teamId, pollData](
            QVariant status, const QJsonDocument& document) {
            if (!pending || pending->finished || !channelGuard)
                return;
            const QString trigger = document.object().value(QStringLiteral("trigger")).toString().trimmed();
            if (status.toInt() != QNetworkReply::NoError || trigger.isEmpty()) {
                pending->finish(false);
                return;
            }

            // Arm before issuing the command: the websocket post may win the
            // race with its HTTP response. A 200 alone proves no poll creation.
            connect(channelGuard.data(), &BackendChannel::onNewPost, pending.data(),
                    [pending, channelId, pollData](const BackendPost& post) {
                        if (pending && !pending->finished && matchesPoll(post, channelId, pollData))
                            pending->finish(true);
                    });
            NetworkRequest request(backend.networkSession(), QStringLiteral("commands/execute"));
            const QJsonObject json {
                {QStringLiteral("channel_id"), channelId},
                {QStringLiteral("command"), buildMatterpollCommand(trigger, pollData)},
                {QStringLiteral("root_id"), pollData.rootId},
                {QStringLiteral("team_id"), teamId},
            };
            const QByteArrayCreator payload(json);
            httpConnector.post(request, payload, HttpResponseCallback(
                [pending](QVariant status, QByteArray response, const QNetworkReply& reply) {
                    if (!pending || pending->finished)
                        return;
                    const int httpStatus = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    if (status.toInt() != QNetworkReply::NoError || httpStatus < 200 || httpStatus >= 300) {
                        qWarning().noquote() << "Matterpoll command failed:" << httpStatus
                                             << QString::fromUtf8(response.left(1024));
                        pending->finish(false);
                    }
                }));
        }));
}

BackendPost* PostCreateService::ingestCreatedPost(const QJsonObject& postObject)
{
    const QString postId = postObject.value(QStringLiteral("id")).toString();
    const QString channelId = postObject.value(QStringLiteral("channel_id")).toString();
    if (postId.isEmpty() || channelId.isEmpty()) {
        return nullptr;
    }

    emit backend.serverPostBodyObserved(postObject);

    BackendChannel* channel = backend.getStorage().getChannelById(channelId);
    if (!channel) {
        return nullptr;
    }

    const bool alreadyKnown = channel->postIdToPost.contains(postId);
    BackendPost* post = channel->addPost(postObject);
    if (post) {
        channel->last_post_at = std::max(channel->last_post_at, post->create_at);
        if (post->root_id.isEmpty())
            channel->last_root_post_at = std::max(channel->last_root_post_at, post->create_at);
        if (!alreadyKnown)
            emit channel->onNewPost(*post);
        // Realtime may already have delivered the body, or may never deliver
        // onNewPost because this acknowledgement made it resident first.
        // Activity is idempotent and must not depend on that delivery order.
        emit backend.localPostAccepted(*channel, *post);
    }
    return post;
}

BackendPost* PostCreateService::ingestEditedPost(const QJsonObject& postObject)
{
    const QString postId = postObject.value(QStringLiteral("id")).toString();
    const QString channelId = postObject.value(QStringLiteral("channel_id")).toString();
    if (postId.isEmpty() || channelId.isEmpty()) {
        return nullptr;
    }

    emit backend.serverPostBodyObserved(postObject);

    BackendChannel* channel = backend.getStorage().getChannelById(channelId);
    if (!channel) {
        return nullptr;
    }

    BackendPost* existing = channel->postIdToPost.value(postId, nullptr);
    if (!existing) {
        existing = channel->addPost(postObject);
        if (existing) {
            emit channel->onNewPost(*existing);
        }
        return existing;
    }

    BackendPost updated(postObject, backend.getStorage());
    channel->editPost(updated);
    return channel->postIdToPost.value(postId, nullptr);
}

} // namespace Mattermost
