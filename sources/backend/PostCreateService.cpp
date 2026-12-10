#include "PostCreateService.h"

#include <algorithm>

#include <QDebug>
#include <QDateTime>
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
    // Backend already forwards errors from the shared network transport.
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
    const NetworkRequest request(backend.networkSession(),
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
    if (!LocalAttachmentMarkdown::resolveForDelivery(
            message, attachments, wireMessage, localReferenceError)) {
        CreatePostResult result;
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
    if (!LocalAttachmentMarkdown::resolveForDelivery(
            message, attachments, wireMessage, localReferenceError)) {
        qWarning().noquote()
            << "Cannot edit post with unresolved inline attachment:"
            << localReferenceError;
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
