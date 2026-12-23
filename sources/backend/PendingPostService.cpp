#include "PendingPostService.h"

#include <algorithm>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QMimeDatabase>
#include <QPointer>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTimer>
#include <QVariant>
#include <QUuid>

#include "Backend.h"
#include "AttachmentUploadService.h"
#include "AttachmentService.h"
#include "DraftService.h"
#include "NetworkRequest.h"
#include "PostCreateService.h"
#include "PostProps.h"
#include "Storage.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"
#include "chat-area/QuotedReplyFormat.h"

namespace Mattermost {
namespace {

constexpr qint64 RetryDelaysMs[] = {
    5 * 1000,
    20 * 1000,
    60 * 1000,
    180 * 1000,
    300 * 1000,
};

QString pendingStoreIdentity(Backend& backend)
{
    const QString userId = backend.getLoginUser().id;
    if (userId.isEmpty()) {
        return {};
    }
    QByteArray material = backend.networkSession().host().toUtf8();
    material.append('\0');
    material.append(userId.toUtf8());
    return QString::fromLatin1(
        QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex());
}

QString conversationKey(const QString& channelId, const QString& rootId)
{
    return channelId + QChar(0x1f) + rootId;
}

} // namespace

PendingPostService::PendingPostService(Storage& accountStorage, DraftService& drafts, QObject* parent)
    : QObject(parent), storage(accountStorage), drafts_(drafts)
{
    // DraftService may not be ready when the durable outbox is first read.
    // Queue the handoff so it cannot re-enter a draft mutation or identity
    // initialization while the encrypted store is being loaded.
    connect(&drafts_, &DraftService::localStoreReady, this,
            &PendingPostService::recoverBacklog, Qt::QueuedConnection);
}

void PendingPostService::setAttachmentService(AttachmentService& service)
{
    attachmentService_ = &service;
}

bool PendingPostService::isSchedulingDraft(const QString& key) const
{
    return backend && backend->postCreator().isSchedulingDraft(key);
}

void PendingPostService::setBackend(Backend* session)
{
    if (backend == session) {
        if (session && !storeLoaded && storage.loginUser) {
            ensureStorePath();
            loadStore();
            storeLoaded = !storePath.isEmpty();
        }
        return;
    }
    if (session && &session->getStorage() != &storage)
        return;
    if (backend)
        detachBackend(*backend);
    if (!session)
        return;
    backend = session;
    if (!storeLoaded && storage.loginUser) {
        ensureStorePath();
        loadStore();
        storeLoaded = !storePath.isEmpty();
    }

    sessionConnections = new QObject(this);
    connect(session, &Backend::sessionEnding, sessionConnections.data(),
            [this, session] { detachBackend(*session); });
    connect(session, &Backend::onNewPost, sessionConnections.data(),
            [this](BackendChannel& channel, const BackendPost& post) {
        handleAuthoritativePost(channel, post);
    });
    auto& uploads = AttachmentUploadService::instance(*session);
    connect(&uploads, &AttachmentUploadService::changed, sessionConnections.data(),
            [this](const QString& id) { handleAttachmentUploadChanged(id); });
    connect(&uploads, &AttachmentUploadService::progressChanged, sessionConnections.data(),
            [this](const QString& id) { handleAttachmentUploadProgress(id); });
}

void PendingPostService::detachBackend(Backend& session)
{
    if (backend != &session)
        return;
    backend.clear();
    delete sessionConnections.data();
    // Unlike a brief socket reconnect, a retired session cannot establish
    // whether an outstanding POST reached the server. Preserve its identity
    // and user intent, but never restart delivery automatically.
    const auto ids = order;
    for (const QString& id : ids) {
        auto* post = mutablePost(id);
        if (!post || post->state == PendingPostState::Failed)
            continue;
        fail(*post, post->attemptCount > 0
            ? tr("Connection closed; delivery not confirmed")
            : tr("Connection closed; retry to send"));
    }
}

void PendingPostService::clear()
{
    if (backend)
        detachBackend(*backend);
    // Preserve unresolved messages for the existing recovered-draft path.
    // Do not remove the durable file simply because this account logs out.
    if (!storePath.isEmpty() && (!order.isEmpty() || persistRetryScheduled))
        persist();
    for (const QString& id : QVector<QString>(order)) {
        if (const auto* post = pendingPost(id))
            emit postRemoved(post->channelId, post->rootId, id);
    }
    for (auto* channel : observedChannels)
        disconnect(channel, nullptr, this, nullptr);
    observedChannels.clear();
    order.clear();
    postsById.clear();
    posts.clear();
    visibilityPredicates.clear();
    confirmedServerPostIds.clear();
    recoveryBacklog.clear();
    storePath.clear();
    storeLoaded = false;
    persistRetryScheduled = false;
}

PendingPostService::~PendingPostService()
{
    if (!storePath.isEmpty()
        && (!posts.empty() || !recoveryBacklog.isEmpty()
            || persistRetryScheduled)) {
        persist();
    }
}

void PendingPostService::setVisibilityPredicate(
    const QString& channelId,
    const QString& rootId,
    VisibilityPredicate predicate)
{
    if (channelId.isEmpty()) {
        return;
    }

    const QString key = conversationKey(channelId, rootId);
    if (predicate) {
        visibilityPredicates.insert(key, std::move(predicate));
    } else {
        visibilityPredicates.remove(key);
    }
}

QString PendingPostService::enqueue(BackendChannel& channel,
                                    const QString& wireMessage,
                                    const QList<PendingAttachment>& attachments,
                                    const QString& rootId,
                                    const QJsonObject& props,
                                    const QString& pendingPostId,
                                    const QJsonObject& metadata)
{
    if (!backend || &channel.storage != &storage || channel.id.isEmpty() || pendingPostId.isEmpty()
        || (wireMessage.isEmpty() && attachments.isEmpty())) {
        return {};
    }
    if (pendingPost(pendingPostId)) {
        return pendingPostId;
    }

    observeChannel(channel);

    auto post = std::make_unique<PendingPost>();
    post->pendingPostId = pendingPostId;
    post->channelId = channel.id;
    post->rootId = rootId;
    post->wireMessage = wireMessage;
    post->props = props;
    post->metadata = metadata;
    post->attachments = attachments;

    auto& uploads = AttachmentUploadService::instance(*backend);
    QString uploadFailure;
    bool waitingForUpload = false;
    for (PendingAttachment& attachment : post->attachments) {
        if (!attachment.fileId.isEmpty()) {
            continue;
        }
        if (attachment.path.isEmpty()) {
            return {};
        }

        if (attachment.uploadId.isEmpty()) {
            attachment.uploadId = uploads.stage(channel, attachment.path);
        } else {
            const AttachmentUpload* existing =
                uploads.upload(attachment.uploadId);
            if (!existing
                || existing->channelId != channel.id
                || existing->path != attachment.path) {
                uploads.stage(channel, attachment.path, attachment.uploadId);
            }
        }

        const AttachmentUpload* upload =
            uploads.upload(attachment.uploadId);
        if (!upload) {
            uploadFailure = tr("Attachment upload could not be started");
            break;
        }
        if (upload->state == AttachmentUploadState::Ready) {
            attachment.fileId = upload->fileId;
        } else if (upload->state == AttachmentUploadState::Failed) {
            uploadFailure = upload->error.isEmpty()
                ? tr("Attachment upload failed") : upload->error;
        } else {
            waitingForUpload = true;
        }
    }
    post->createdAt = QDateTime::currentMSecsSinceEpoch();
    post->retryWindowStartedAt = post->createdAt;
    post->authoritativeTailAtEnqueue =
        conversationTailAtEnqueue(channel, rootId);
    if (!uploadFailure.isEmpty()) {
        post->state = PendingPostState::Failed;
        post->failureText = uploadFailure;
    } else if (waitingForUpload) {
        post->state = PendingPostState::Uploading;
    } else {
        post->state = PendingPostState::Queued;
    }
    rebuildSnapshot(*post);

    const QString id = post->pendingPostId;
    const qint64 retryWindowStartedAt = post->retryWindowStartedAt;
    posts.push_back(std::move(post));
    postsById.insert(id, posts.back().get());
    order.push_back(id);
    if (!persist()) {
        PendingPost* failed = postsById.value(id, nullptr);
        if (failed) {
            for (const PendingAttachment& attachment : failed->attachments) {
                uploads.release(attachment.uploadId);
            }
        }
        order.removeAll(id);
        postsById.remove(id);
        posts.erase(
            std::remove_if(
                posts.begin(), posts.end(),
                [&id](const std::unique_ptr<PendingPost>& candidate) {
                    return candidate && candidate->pendingPostId == id;
                }),
            posts.end());
        return {};
    }

    // Register local-only identities before any frontend materializes the row.
    if (attachmentService_) {
        const auto* accepted = pendingPost(id);
        for (int i = 0; i < accepted->attachments.size(); ++i) {
            const auto& attachment = accepted->attachments.at(i);
            if (!attachment.path.isEmpty())
                attachmentService_->rememberLocalFile(
                    attachmentPresentationId(*accepted, i), attachment.path);
        }
    }

    // Direct postAdded observers may close the originating conversation or
    // retire the account. Copy the destination before notifying them.
    const QString channelId = channel.id;
    const QString threadId = rootId;
    const QPointer<PendingPostService> guard(this);
    emit postAdded(channelId, threadId, id);
    if (!guard)
        return id;

    QTimer::singleShot(0, this, [guard, channelId, threadId] {
        if (guard) {
            guard->tryStartConversation(channelId, threadId);
        }
    });

    scheduleRetryDeadline(id, retryWindowStartedAt);

    return id;
}

QString PendingPostService::newPendingPostId(qint64 now)
{
    if (!backend || !storage.loginUser)
        return {};
    lastPendingPostTime_ = qMax(now, lastPendingPostTime_ + 1);
    return storage.loginUser->id + QLatin1Char(':') + QString::number(lastPendingPostTime_)
        + QLatin1Char(':') + QUuid::createUuid().toString(QUuid::Id128);
}

bool PendingPostService::matchesConfirmation(const QString& id, const BackendPost& post) const
{
    const auto* pending = pendingPost(id);
    return pending && storage.loginUser && !post.id.isEmpty()
        && !post.user_id.isEmpty() && post.user_id == storage.loginUser->id
        && post.channel_id == pending->channelId && post.root_id == pending->rootId
        && (post.pending_post_id.isEmpty() || post.pending_post_id == id);
}

QString PendingPostService::enqueueMessage(BackendChannel& channel, const QString& message,
                                           const QList<PendingAttachment>& attachments,
                                           const QString& rootId, const QString& replyToPostId,
                                           const QString& pendingPostId,
                                           const QJsonObject& metadata)
{
    if (&channel.storage != &storage)
        return {};
    QJsonObject props;
    QString wireMessage = message;
    if (!replyToPostId.isEmpty()) {
        props.insert(PostProps::ReplyToPostId, replyToPostId);
        if (const auto* quoted = channel.postIdToPost.value(replyToPostId, nullptr)) {
            wireMessage.prepend(QuotedReplyFormat::buildFallback(
                quoted->id, quoted->getDisplayAuthorName(), quoted->message, !quoted->files.empty()));
        } else {
            qWarning() << "Quoted reply target is not materialized:" << replyToPostId;
        }
    }
    return enqueue(channel, wireMessage, attachments, rootId, props, pendingPostId, metadata);
}

QVector<QString> PendingPostService::pendingIds(const QString& channelId,
                                                const QString& rootId, ChannelHistoryMode mode) const
{
    QVector<QString> result;
    result.reserve(order.size());
    for (const QString& id : order) {
        const PendingPost* post = pendingPost(id);
        if (post && post->channelId == channelId && (mode == ChannelHistoryMode::Inline || post->rootId == rootId)) {
            result.push_back(id);
        }
    }
    return result;
}

const PendingPost* PendingPostService::pendingPost(const QString& pendingPostId) const
{
    return postsById.value(pendingPostId, nullptr);
}

PendingPost* PendingPostService::mutablePost(const QString& pendingPostId)
{
    return postsById.value(pendingPostId, nullptr);
}

BackendPost* PendingPostService::snapshot(const QString& pendingPostId) const
{
    const PendingPost* post = pendingPost(pendingPostId);
    return post && post->snapshot ? post->snapshot.get() : nullptr;
}

std::shared_ptr<BackendPost> PendingPostService::snapshotLease(
    const QString& pendingPostId) const
{
    const PendingPost* post = pendingPost(pendingPostId);
    return post ? post->snapshot : std::shared_ptr<BackendPost>();
}

QString PendingPostService::firstPendingId(const QString& channelId,
                                           const QString& rootId) const
{
    for (const QString& id : order) {
        const PendingPost* post = pendingPost(id);
        if (post && post->channelId == channelId && post->rootId == rootId) {
            return id;
        }
    }
    return {};
}

QString PendingPostService::attachmentPresentationId(const PendingPost& post, int index)
{
    const auto& attachment = post.attachments.at(index);
    if (attachment.path.isEmpty())
        return attachment.fileId;
    // Stable for the lifetime of the optimistic row, independent of upload
    // completion and retry. This ID is never a Mattermost wire identity.
    return QStringLiteral("local-pending-") + QString::fromLatin1(
        QCryptographicHash::hash(post.pendingPostId.toUtf8() + ':' + QByteArray::number(index),
                                 QCryptographicHash::Sha256).toHex());
}

void PendingPostService::rebuildSnapshot(PendingPost& post)
{
    QJsonObject raw {
        {QStringLiteral("id"), post.pendingPostId},
        {QStringLiteral("pending_post_id"), post.pendingPostId},
        {QStringLiteral("channel_id"), post.channelId},
        {QStringLiteral("root_id"), post.rootId},
        {QStringLiteral("message"), post.wireMessage},
        {QStringLiteral("props"), post.props},
        {QStringLiteral("metadata"), post.metadata},
        {QStringLiteral("create_at"), QJsonValue::fromVariant(post.createdAt)},
        {QStringLiteral("update_at"), QJsonValue::fromVariant(post.createdAt)},
        {QStringLiteral("user_id"), storage.loginUser ? storage.loginUser->id : QString()},
        {QStringLiteral("_mmqt_sender_name"), storage.loginUser ? storage.loginUser->getDisplayName() : QString()},
    };
    post.snapshot = std::make_shared<BackendPost>(raw, storage);
    for (int i = 0; i < post.attachments.size(); ++i) {
        const auto& attachment = post.attachments.at(i);
        const QFileInfo info(attachment.path);
        const auto name = info.fileName().isEmpty() ? attachment.fileId : info.fileName();
        const auto mime = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension).name();
        post.snapshot->files.emplace_back(QJsonObject{
            {QStringLiteral("id"), attachmentPresentationId(post, i)},
            {QStringLiteral("name"), name},
            {QStringLiteral("mime_type"), mime},
            {QStringLiteral("extension"), info.suffix()},
            {QStringLiteral("size"), QJsonValue::fromVariant(info.isFile() ? info.size() : qint64(0))}
        });
    }
}

quint64 PendingPostService::conversationTailAtEnqueue(
    BackendChannel& channel,
    const QString& rootId) const
{
    if (rootId.isEmpty()) {
        return channel.last_root_post_at;
    }

    BackendPost* root = channel.postIdToPost.value(rootId, nullptr);
    return root ? root->last_reply_at : 0;
}

void PendingPostService::observeChannel(BackendChannel& channel)
{
    if (observedChannels.contains(&channel)) {
        return;
    }
    observedChannels.insert(&channel);

    connect(&channel, &BackendChannel::onNewPosts, this,
            [this, guard = QPointer<BackendChannel>(&channel)](
                const ChannelNewPosts& collection) {
        if (!guard) {
            return;
        }
        for (const ChannelNewPostsChunk& chunk : collection.postsToAdd) {
            for (BackendPost* post : chunk.postsToAdd) {
                if (post) {
                    handleAuthoritativePost(*guard, *post);
                }
            }
        }
    });
    connect(&channel, &QObject::destroyed, this, [this, ptr = &channel] {
        observedChannels.remove(ptr);
    });
}

void PendingPostService::tryStartConversation(const QString& channelId,
                                              const QString& rootId)
{
    if (!backend)
        return;
    const QVector<QString> ids = pendingIds(channelId, rootId);
    if (ids.isEmpty()) {
        return;
    }

    PendingPost* head = mutablePost(ids.first());
    if (!head) {
        return;
    }

    QVector<PendingPost*> newlyBlocked;
    for (int i = 1; i < ids.size(); ++i) {
        PendingPost* later = mutablePost(ids.at(i));
        if (!later || later->state == PendingPostState::Failed) {
            continue;
        }
        if (later->state != PendingPostState::Blocked) {
            later->state = PendingPostState::Blocked;
            later->failureText.clear();
            ++later->generation;
            newlyBlocked.push_back(later);
        }
    }
    if (!newlyBlocked.isEmpty()) {
        for (PendingPost* later : newlyBlocked) {
            emit postChanged(later->channelId, later->rootId,
                             later->pendingPostId);
        }
    }

    if (!head->retryWindowStartedAt || head->state == PendingPostState::Failed
        || head->state == PendingPostState::Uploading
        || head->state == PendingPostState::Sending
        || head->state == PendingPostState::RetryWait) {
        return;
    }

    if (head->interveningPostCount >= MaxInterveningPosts) {
        fail(*head, tr("Conversation advanced while this message was pending"));
        return;
    }
    if (QDateTime::currentMSecsSinceEpoch() - head->retryWindowStartedAt >= RetryWindowMs) {
        fail(*head, tr("Sending timed out after 10 minutes"));
        return;
    }

    head->state = PendingPostState::Queued;
    head->failureText.clear();
    ++head->generation;
    const quint64 generation = head->generation;
    emit postChanged(head->channelId, head->rootId, head->pendingPostId);

    const QString id = head->pendingPostId;
    QPointer<PendingPostService> guard(this);
    QTimer::singleShot(0, this, [guard, id, generation] {
        PendingPost* current = guard ? guard->mutablePost(id) : nullptr;
        if (current && current->generation == generation
            && current->state == PendingPostState::Queued) {
            guard->attempt(id);
        }
    });
}

void PendingPostService::attempt(const QString& pendingPostId)
{
    PendingPost* post = mutablePost(pendingPostId);
    if (!backend || !post || firstPendingId(post->channelId, post->rootId) != pendingPostId) {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (post->attemptCount >= MaxAttempts) {
        fail(*post, tr("Maximum send attempts reached"));
        return;
    }
    if (now - post->retryWindowStartedAt >= RetryWindowMs) {
        fail(*post, tr("Sending timed out after 10 minutes"));
        return;
    }
    if (post->interveningPostCount >= MaxInterveningPosts) {
        fail(*post, tr("Conversation advanced while this message was pending"));
        return;
    }

    BackendChannel* channel = storage.getChannelById(post->channelId);
    if (!channel) {
        fail(*post, tr("Conversation is no longer available"));
        return;
    }

    if (!attachmentsReady(*post)) {
        post->state = PendingPostState::Uploading;
        post->failureText.clear();
        ++post->generation;
        emit postChanged(post->channelId, post->rootId, post->pendingPostId);
        return;
    }

    ++post->attemptCount;
    post->state = PendingPostState::Sending;
    post->failureText.clear();
    const quint64 requestGeneration = ++post->generation;
    emit postChanged(post->channelId, post->rootId, post->pendingPostId);

    const QString id = post->pendingPostId;
    QPointer<PendingPostService> guard(this);
    PostCreateService::instance(*backend).createPostDetailed(
        *channel,
        post->wireMessage,
        attachmentFileIds(*post),
        post->rootId,
        post->props,
        post->pendingPostId,
        [guard, sessionGuard = QPointer<QObject>(sessionConnections), id, requestGeneration](PostCreateService::CreatePostResult result) {
        PendingPostService* service = guard.data();
        if (!service || !sessionGuard) {
            return;
        }

        PendingPost* current = service->mutablePost(id);
        if (!current) {
            return;
        }
        if (result.post) {
            if (service->matchesConfirmation(id, *result.post))
                service->confirm(id, result.post->id);
            else if (current->generation == requestGeneration)
                service->fail(*current, service->tr("Inconsistent server response, delivery unknown"));
            return;
        }
        if (current->generation != requestGeneration
            || current->state == PendingPostState::Failed) {
            return;
        }

        if (result.httpStatus >= 200 && result.httpStatus < 300) {
            service->fail(*current, service->tr("Missing server confirmation, delivery unknown"));
            return;
        }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const bool attemptsRemaining =
            current->attemptCount < MaxAttempts;
        const bool timeRemaining =
            now - current->retryWindowStartedAt < RetryWindowMs;
        const bool conversationStillCurrent =
            current->interveningPostCount < MaxInterveningPosts;

        if (result.retryable() && attemptsRemaining && timeRemaining
            && conversationStillCurrent) {
            service->scheduleRetry(*current);
            return;
        }

        if (!conversationStillCurrent) {
            service->fail(
                *current,
                service->tr("Three newer messages arrived before this message was sent"));
            return;
        }
        if (!timeRemaining) {
            service->fail(*current,
                          service->tr("Sending timed out after 10 minutes"));
            return;
        }
        if (!attemptsRemaining && result.retryable()) {
            service->fail(*current,
                          service->tr("Maximum send attempts reached"));
            return;
        }

        QString reason = result.errorText.trimmed();
        if (reason.isEmpty() && result.httpStatus > 0) {
            reason = service->tr("Server returned HTTP %1").arg(result.httpStatus);
        }
        if (reason.isEmpty()) {
            reason = service->tr("Message could not be sent");
        }
        service->fail(*current, reason);
    }, post->metadata);
}

void PendingPostService::scheduleRetry(PendingPost& post)
{
    if (post.attemptCount <= 0 || post.attemptCount >= MaxAttempts) {
        fail(post, tr("Maximum send attempts reached"));
        return;
    }

    const int delayIndex = std::min(
        post.attemptCount - 1,
        static_cast<int>(sizeof(RetryDelaysMs) / sizeof(RetryDelaysMs[0])) - 1);
    qint64 delay = RetryDelaysMs[delayIndex];
    const qint64 remaining =
        RetryWindowMs - (QDateTime::currentMSecsSinceEpoch() - post.retryWindowStartedAt);
    if (remaining <= 0) {
        fail(post, tr("Sending timed out after 10 minutes"));
        return;
    }
    delay = std::min(delay, remaining);

    post.state = PendingPostState::RetryWait;
    post.failureText.clear();
    const quint64 generation = ++post.generation;
    const QString id = post.pendingPostId;
    emit postChanged(post.channelId, post.rootId, id);

    QPointer<PendingPostService> guard(this);
    QTimer::singleShot(static_cast<int>(delay), this,
                       [guard, id, generation] {
        PendingPost* current = guard ? guard->mutablePost(id) : nullptr;
        if (!current || current->generation != generation
            || current->state != PendingPostState::RetryWait) {
            return;
        }
        current->state = PendingPostState::Queued;
        ++current->generation;
        emit guard->postChanged(current->channelId, current->rootId, id);
        guard->tryStartConversation(current->channelId, current->rootId);
    });
}

void PendingPostService::scheduleRetryDeadline(
    const QString& pendingPostId,
    qint64 retryWindowStartedAt)
{
    // The first post attempt is impossible while a resumable attachment
    // is still transferring. It has its own bounded network retry policy.
    auto* post = mutablePost(pendingPostId);
    if (backend && post && post->attemptCount == 0 && post->retryWindowStartedAt == retryWindowStartedAt) {
        for (const auto& attachment : post->attachments) {
            const auto* record = backend->attachmentUploads().upload(attachment.uploadId);
            if (attachment.fileId.isEmpty() && record && record->transfer) {
                post->retryWindowStartedAt = 0;
                return;
            }
        }
    }
    QPointer<PendingPostService> guard(this);
    QTimer::singleShot(
        static_cast<int>(RetryWindowMs), this,
        [guard, pendingPostId, retryWindowStartedAt] {
        PendingPost* current =
            guard ? guard->mutablePost(pendingPostId) : nullptr;
        if (!current || current->state == PendingPostState::Failed
            || current->retryWindowStartedAt != retryWindowStartedAt) {
            return;
        }

        // The time budget stops future retries; it cannot revoke an HTTP
        // request that may already have reached the server. Keep an in-flight
        // head non-cancellable until that request resolves, then either confirm
        // it or fail it without scheduling another attempt.
        if (current->state == PendingPostState::Sending) {
            return;
        }
        guard->fail(*current, guard->tr("Sending timed out after 10 minutes"));
    });
}

void PendingPostService::fail(PendingPost& post, const QString& reason)
{
    post.state = PendingPostState::Failed;
    post.failureText = reason;
    ++post.generation;
    emit postChanged(post.channelId, post.rootId, post.pendingPostId);
}

bool PendingPostService::retry(const QString& pendingPostId)
{
    PendingPost* post = mutablePost(pendingPostId);
    if (!backend || !post || post->state != PendingPostState::Failed) {
        return false;
    }

    post->attemptCount = 0;
    post->interveningPostCount = 0;
    post->interveningPostIds.clear();
    post->retryWindowStartedAt = QDateTime::currentMSecsSinceEpoch();
    BackendChannel* channel =
        storage.getChannelById(post->channelId);
    if (channel) {
        post->authoritativeTailAtEnqueue =
            conversationTailAtEnqueue(*channel, post->rootId);
        observeChannel(*channel);
    }

    auto& uploads = AttachmentUploadService::instance(*backend);
    bool waitingForUpload = false;
    post->state = PendingPostState::Uploading;
    post->failureText.clear();
    ++post->generation;
    emit postChanged(post->channelId, post->rootId, post->pendingPostId);

    for (PendingAttachment& attachment : post->attachments) {
        if (!attachment.fileId.isEmpty()) {
            continue;
        }
        AttachmentUpload const* upload =
            uploads.upload(attachment.uploadId);
        if (!upload && channel && !attachment.path.isEmpty()) {
            if (attachment.uploadId.isEmpty()) {
                attachment.uploadId =
                    uploads.stage(*channel, attachment.path);
            } else {
                uploads.stage(
                    *channel, attachment.path, attachment.uploadId);
            }
            upload = uploads.upload(attachment.uploadId);
        }

        if (upload && upload->state == AttachmentUploadState::Ready) {
            attachment.fileId = upload->fileId;
            continue;
        }
        waitingForUpload = true;
        if (upload && upload->state == AttachmentUploadState::Failed) {
            uploads.retry(attachment.uploadId);
        }
    }

    if (!waitingForUpload) {
        post->state = PendingPostState::Queued;
        ++post->generation;
        emit postChanged(post->channelId, post->rootId, post->pendingPostId);
    }

    scheduleRetryDeadline(post->pendingPostId, post->retryWindowStartedAt);

    const QString channelId = post->channelId;
    const QString rootId = post->rootId;
    QPointer<PendingPostService> guard(this);
    QTimer::singleShot(0, this, [guard, channelId, rootId] {
        if (guard) {
            guard->tryStartConversation(channelId, rootId);
        }
    });
    return true;
}

bool PendingPostService::cancel(const QString& pendingPostId)
{
    if (!pendingPost(pendingPostId)) {
        return false;
    }
    remove(pendingPostId, true);
    return true;
}

void PendingPostService::confirm(const QString& pendingPostId,
                                 const QString& serverPostId)
{
    if (!pendingPost(pendingPostId)) {
        return;
    }

    if (!serverPostId.isEmpty()) {
        confirmedServerPostIds.insert(serverPostId);

        // HTTP acknowledgement may win the race with websocket delivery. Keep
        // the server ID only for the maximum retry horizon: after that, an old
        // echo is older than any still-eligible automatic retry anyway.
        QPointer<PendingPostService> guard(this);
        QTimer::singleShot(static_cast<int>(RetryWindowMs), this,
                           [guard, serverPostId] {
            if (guard) {
                guard->confirmedServerPostIds.remove(serverPostId);
            }
        });
    }

    // Associate acknowledged server IDs with the very files whose upload
    // was started. Do not label a modified/replaced file as the remote original.
    if (attachmentService_ && backend) {
        const auto* post = pendingPost(pendingPostId);
        const auto& uploads = AttachmentUploadService::instance(*backend);
        for (const auto& attachment : post->attachments) {
            const auto* upload = uploads.upload(attachment.uploadId);
            const QFileInfo info(attachment.path);
            if (upload && upload->state == AttachmentUploadState::Ready
                && upload->fileId == attachment.fileId && upload->path == attachment.path
                && info.isFile() && info.size() == upload->sourceSize
                && info.lastModified() == upload->sourceModified)
                attachmentService_->rememberLocalFile(attachment.fileId, attachment.path);
        }
    }
    emit postConfirmed(pendingPostId, serverPostId);
    remove(pendingPostId, true, true);
}

void PendingPostService::remove(const QString& pendingPostId, bool startNext, bool confirmed)
{
    PendingPost* current = mutablePost(pendingPostId);
    if (!current) {
        return;
    }
    const QString channelId = current->channelId;
    const QString rootId = current->rootId;
    QSet<QString> managedPaths;
    for (const auto& attachment : current->attachments) {
        if (AttachmentUploadService::isManagedLocalFile(attachment.path))
            managedPaths.insert(attachment.path);
    }

    if (backend) {
        auto& uploads = AttachmentUploadService::instance(*backend);
        for (const PendingAttachment& attachment : current->attachments)
            uploads.release(attachment.uploadId);
    }

    // Presentation consumers hold a reference to the synthetic BackendPost.
    // Publish the structural removal while that snapshot is still alive so
    // LongListWidget can destroy the materialized row synchronously first.
    emit postRemoved(channelId, rootId, pendingPostId);

    order.removeAll(pendingPostId);
    postsById.remove(pendingPostId);
    posts.erase(
        std::remove_if(posts.begin(), posts.end(),
                       [&pendingPostId](const std::unique_ptr<PendingPost>& post) {
            return post && post->pendingPostId == pendingPostId;
        }),
        posts.end());
    const bool durableRemoval = persistBestEffort();
    // Never delete files before durable removal. Failed persistence may leave
    // a recoverable record on disk; retaining a file is safer than data loss.
    // A confirmed message and an open local media viewer can still use these
    // originals. The existing orphan sweep reclaims app-owned copies at a
    // later startup; cancellation still releases them immediately.
    if (durableRemoval && !confirmed && !managedPaths.isEmpty()) {
        for (const auto& post : posts)
            for (const auto& attachment : post->attachments)
                managedPaths.remove(attachment.path);
        for (const auto& record : recoveryBacklog)
            for (const auto& path : record.value(QStringLiteral("attachment_paths")).toArray())
                managedPaths.remove(path.toString());
        for (const auto& draft : drafts_.drafts())
            for (const auto& path : draft.attachmentPaths)
                managedPaths.remove(path);
        for (const auto& path : managedPaths)
            AttachmentUploadService::removeManagedLocalFile(path);
    }

    if (startNext) {
        QPointer<PendingPostService> guard(this);
        QTimer::singleShot(0, this, [guard, channelId, rootId] {
            if (guard) {
                guard->tryStartConversation(channelId, rootId);
            }
        });
    }
}

void PendingPostService::handleAuthoritativePost(
    BackendChannel& channel,
    const BackendPost& post)
{
    if (!post.id.isEmpty() && confirmedServerPostIds.contains(post.id)) {
        // Most commonly this is the websocket echo of a post already ingested
        // and confirmed by the HTTP response. It is the same authoritative
        // message, not conversation progress past the next queued local post.
        return;
    }

    if (!post.pending_post_id.isEmpty()
        && channel.id == post.channel_id && matchesConfirmation(post.pending_post_id, post)) {
        // This is confirmation of one of our own optimistic rows. It advances
        // authoritative topology but is expected FIFO progress, not a
        // conversation-advanced penalty for later queued messages.
        confirm(post.pending_post_id, post.id);
        return;
    }

    const QString logicalRoot = post.root_id;
    const QVector<QString> ids = pendingIds(channel.id, logicalRoot);
    if (ids.isEmpty() || post.id.isEmpty()
        || !isVisibleAuthoritativePost(channel.id, logicalRoot, post)) {
        return;
    }

    bool changed = false;
    PendingPost* failedHead = nullptr;
    for (const QString& id : ids) {
        PendingPost* pending = mutablePost(id);
        if (!pending
            || pending->interveningPostIds.contains(post.id)
            || (pending->authoritativeTailAtEnqueue > 0
                && post.create_at <= pending->authoritativeTailAtEnqueue)) {
            continue;
        }

        pending->interveningPostIds.insert(post.id);
        pending->interveningPostCount =
            pending->interveningPostIds.size();
        changed = true;

        if (id == ids.first()
            && pending->state != PendingPostState::Failed
            && pending->state != PendingPostState::Sending
            && pending->interveningPostCount >= MaxInterveningPosts) {
            pending->state = PendingPostState::Failed;
            pending->failureText =
                tr("Three newer messages arrived before this message was sent");
            ++pending->generation;
            failedHead = pending;
        }
    }

    if (!changed) {
        return;
    }

    // Retry/cutoff state is session-only. The durable file stores unresolved
    // message intent, not transport state, because restart never resumes it.
    if (failedHead) {
        emit postChanged(failedHead->channelId, failedHead->rootId,
                         failedHead->pendingPostId);
    }
}

bool PendingPostService::isVisibleAuthoritativePost(
    const QString& channelId,
    const QString& rootId,
    const BackendPost& post) const
{
    const auto it = visibilityPredicates.constFind(
        conversationKey(channelId, rootId));
    return it == visibilityPredicates.cend() || !it.value()
        || it.value()(post);
}

bool PendingPostService::persistBestEffort()
{
    if (persist()) {
        persistRetryScheduled = false;
        return true;
    }
    if (persistRetryScheduled) {
        return false;
    }

    persistRetryScheduled = true;
    QPointer<PendingPostService> guard(this);
    QTimer::singleShot(5000, this, [guard] {
        if (!guard || !guard->persistRetryScheduled || guard->storePath.isEmpty()) {
            return;
        }
        guard->persistRetryScheduled = false;
        guard->persistBestEffort();
    });
    return false;
}

bool PendingPostService::attachmentsReady(const PendingPost& post) const
{
    for (const PendingAttachment& attachment : post.attachments) {
        if (attachment.fileId.isEmpty()) {
            return false;
        }
    }
    return true;
}

QList<QString> PendingPostService::attachmentFileIds(
    const PendingPost& post) const
{
    QList<QString> result;
    result.reserve(post.attachments.size());
    for (const PendingAttachment& attachment : post.attachments) {
        if (!attachment.fileId.isEmpty()) {
            result.push_back(attachment.fileId);
        }
    }
    return result;
}

void PendingPostService::handleAttachmentUploadChanged(
    const QString& uploadId)
{
    if (!backend || uploadId.isEmpty()) {
        return;
    }

    const AttachmentUpload* upload =
        AttachmentUploadService::instance(*backend).upload(uploadId);
    if (!upload) {
        return;
    }

    QSet<QString> conversations;
    for (const auto& owned : posts) {
        PendingPost* post = owned.get();
        if (!post) {
            continue;
        }

        bool matched = false;
        for (PendingAttachment& attachment : post->attachments) {
            if (attachment.uploadId != uploadId
                || !attachment.fileId.isEmpty()) {
                continue;
            }
            matched = true;
            if (upload->state == AttachmentUploadState::Ready) {
                attachment.fileId = upload->fileId;
            }
        }
        if (!matched) {
            continue;
        }

        conversations.insert(conversationKey(post->channelId, post->rootId));

        if (upload->state == AttachmentUploadState::Failed) {
            if (post->state != PendingPostState::Failed) {
                fail(*post, upload->error.isEmpty()
                    ? tr("Attachment upload failed") : upload->error);
            } else {
                emit postChanged(post->channelId, post->rootId, post->pendingPostId);
            }
            continue;
        }

        if (!post->retryWindowStartedAt && post->state != PendingPostState::Failed && attachmentsReady(*post)) {
            post->retryWindowStartedAt = QDateTime::currentMSecsSinceEpoch();
            scheduleRetryDeadline(post->pendingPostId, post->retryWindowStartedAt);
        }
        if (post->state == PendingPostState::Uploading
            && attachmentsReady(*post)) {
            post->state = PendingPostState::Queued;
            post->failureText.clear();
            ++post->generation;
            emit postChanged(
                post->channelId, post->rootId, post->pendingPostId);
        } else {
            emit postChanged(
                post->channelId, post->rootId, post->pendingPostId);
        }
    }

    if (!conversations.isEmpty()) {
        persistBestEffort();
    }

    const QSet<QString> affectedConversations = conversations;
    for (const QString& key : affectedConversations) {
        const int separator = key.indexOf(QChar(0x1f));
        if (separator < 0) {
            continue;
        }
        tryStartConversation(
            key.left(separator), key.mid(separator + 1));
    }
}

int PendingPostService::attachmentUploadProgress(
    const PendingPost& post) const
{
    if (!backend)
        return -1;
    qint64 sent = 0;
    qint64 total = 0;
    bool hasMeasuredUpload = false;
    const AttachmentUploadService& uploads =
        AttachmentUploadService::instance(*backend);

    for (const PendingAttachment& attachment : post.attachments) {
        if (attachment.uploadId.isEmpty()) {
            continue;
        }

        const AttachmentUpload* upload = uploads.upload(attachment.uploadId);
        if (!upload) {
            continue;
        }
        if (upload->state == AttachmentUploadState::Uploading
            && upload->bytesTotal <= 0) {
            return -1;
        }
        if (upload->bytesTotal <= 0) {
            continue;
        }

        hasMeasuredUpload = true;
        total += upload->bytesTotal;
        sent += upload->state == AttachmentUploadState::Ready
            ? upload->bytesTotal
            : qBound<qint64>(0, upload->bytesSent, upload->bytesTotal);
    }

    if (!hasMeasuredUpload || total <= 0) {
        return -1;
    }
    return qBound(0, static_cast<int>((sent * 100) / total), 100);
}

QHash<QString, QString> PendingPostService::attachmentUploadLabels(const PendingPost& post, QHash<QString, int>* progress) const
{
    QHash<QString, QString> labels;
    const auto* uploads = backend ? &AttachmentUploadService::instance(*backend) : nullptr;
    for (int i = 0; i < post.attachments.size(); ++i) {
        const auto& attachment = post.attachments.at(i);
        const auto id = attachmentPresentationId(post, i);
        if (!attachment.fileId.isEmpty()) {
            if (!attachment.path.isEmpty())
                labels.insert(id, tr("Waiting for message confirmation…"));
            continue;
        }
        const auto* upload = uploads ? uploads->upload(attachment.uploadId) : nullptr;
        QString label;
        if (!upload || upload->state == AttachmentUploadState::Failed)
            label = tr("Upload failed");
        else if (upload->state == AttachmentUploadState::Uploading) {
            if (progress && upload->progressPercent >= 0)
                progress->insert(id, qBound(0, upload->progressPercent, 100));
            if (upload->progressPercent >= 100)
                label = tr("Waiting for server…");
            else if (upload->progressPercent >= 0)
                label = tr("Uploading %1%").arg(upload->progressPercent);
            else
                label = tr("Uploading…");
        }
        if (!label.isEmpty())
            labels.insert(id, label);
    }
    return labels;
}

void PendingPostService::handleAttachmentUploadProgress(
    const QString& uploadId)
{
    if (uploadId.isEmpty()) {
        return;
    }

    for (const auto& owned : posts) {
        PendingPost* post = owned.get();
        if (!post) {
            continue;
        }

        const bool matched = std::any_of(
            post->attachments.cbegin(),
            post->attachments.cend(),
            [&uploadId](const PendingAttachment& attachment) {
                return attachment.uploadId == uploadId && attachment.fileId.isEmpty();
            });
        if (matched) {
            emit postChanged(
                post->channelId, post->rootId, post->pendingPostId);
        }
    }
}

QString PendingPostService::stateText(PendingPostState state,
                                      int attemptCount,
                                      int interveningPostCount,
                                      const QString& failureText,
                                      int uploadPercent)
{
    switch (state) {
    case PendingPostState::Uploading:
        if (uploadPercent >= 100)
            return QObject::tr("Waiting for server…");
        return uploadPercent >= 0
            ? QObject::tr("Uploading attachment… %1%").arg(uploadPercent)
            : QObject::tr("Uploading attachment…");
    case PendingPostState::Queued:
        return QObject::tr("Queued");
    case PendingPostState::Sending:
        return attemptCount > 1
            ? QObject::tr("Sending · attempt %1 of %2")
                  .arg(attemptCount).arg(MaxAttempts)
            : QObject::tr("Sending…");
    case PendingPostState::RetryWait:
        return QObject::tr("Waiting to retry · attempt %1 of %2")
            .arg(attemptCount).arg(MaxAttempts);
    case PendingPostState::Blocked:
        return QObject::tr("Waiting for previous message");
    case PendingPostState::Failed:
        if (!failureText.isEmpty()) {
            return QObject::tr("Failed · %1").arg(failureText);
        }
        if (interveningPostCount >= MaxInterveningPosts) {
            return QObject::tr("Failed · conversation moved on");
        }
        return QObject::tr("Failed to send");
    }
    return {};
}

void PendingPostService::ensureStorePath()
{
    if (!backend)
        return;
    const QString identity = pendingStoreIdentity(*backend);
    if (identity.isEmpty()) {
        return;
    }
    const QString base =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    storePath = QDir(base).filePath(
        QStringLiteral("outbox/") + identity + QStringLiteral(".json"));
}

void PendingPostService::loadStore()
{
    if (!backend || storePath.isEmpty()) {
        return;
    }

    QFile file(storePath);
    if (!file.exists()) {
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }

    QJsonParseError error;
    const QJsonDocument document =
        QJsonDocument::fromJson(file.readAll(), &error);
    file.close();
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return;
    }
    const QJsonObject root = document.object();
    const int version = root.value(QStringLiteral("version")).toInt();
    if (version != 1 && version != 2) {
        return;
    }

    // Read the durable backlog immediately, even before the draft key
    // arrives, so a newly enqueued post cannot overwrite old unsent intent.
    recoveryBacklog.clear();
    for (const auto& value : root.value(QStringLiteral("posts")).toArray()) {
        if (value.isObject())
            recoveryBacklog.push_back(value.toObject());
    }
    recoverBacklog();
}

void PendingPostService::recoverBacklog()
{
    if (storePath.isEmpty() || recoveryBacklog.isEmpty() || recoveringBacklog
        || !drafts_.localStoreLoaded())
        return;

    QScopedValueRollback<bool> recovering(recoveringBacklog, true);
    const QString recoveryPath = storePath;
    const auto backlog = recoveryBacklog;
    // Never replay old messages. Move the durable prefix into encrypted
    // recovered drafts and leave the rest in the outbox on any failure.
    auto& drafts = drafts_;
    int index = 0;
    for (; index < backlog.size(); ++index) {
        const QJsonObject& object = backlog.at(index);
        const QString pendingPostId =
            object.value(QStringLiteral("pending_post_id")).toString();
        const QString channelId =
            object.value(QStringLiteral("channel_id")).toString();
        const QString rootId =
            object.value(QStringLiteral("root_id")).toString();
        const QString wireMessage =
            object.value(QStringLiteral("message")).toString();
        const QJsonObject props =
            object.value(QStringLiteral("props")).toObject();
        QStringList attachmentPaths;
        const QJsonArray pathValues =
            object.value(QStringLiteral("attachment_paths")).toArray();
        attachmentPaths.reserve(pathValues.size());
        for (const QJsonValue& pathValue : pathValues) {
            const QString path = pathValue.toString();
            if (!path.isEmpty()) {
                attachmentPaths.push_back(path);
            }
        }
        const QString replyToPostId =
            props.value(QString::fromLatin1(PostProps::ReplyToPostId))
                .toString();

        if (pendingPostId.isEmpty() || channelId.isEmpty()
            || (wireMessage.isEmpty() && attachmentPaths.isEmpty())) {
            continue;
        }

        const QString message = replyToPostId.isEmpty()
            ? wireMessage
            : QuotedReplyFormat::stripFallback(wireMessage);
        if (message.isEmpty() && attachmentPaths.isEmpty()) {
            continue;
        }

        if (drafts.addRecoveredDraft(
                channelId, rootId, message, replyToPostId,
                attachmentPaths, pendingPostId)
            .isEmpty()) {
            break;
        }
        if (storePath != recoveryPath)
            return; // A direct observer retired the account.

        // A crash can happen after the outbox handoff is durable but just
        // before finishSend() removes the ordinary composer draft. Once the
        // recovered entry is durable, discard only that exact stale duplicate.
        // A different ordinary draft in the same conversation remains intact.
        DraftEntry ordinaryDraft;
        if (drafts.findDraft(channelId, rootId, ordinaryDraft)
            && ordinaryDraft.message == message
            && ordinaryDraft.replyToPostId == replyToPostId
            && ordinaryDraft.attachmentPaths == attachmentPaths) {
            drafts.removeDraft(channelId, rootId);
        }
        if (storePath != recoveryPath)
            return;
    }

    // Only the already-durable prefix can disappear. Persist through the
    // normal serializer, which also retains any newly enqueued live posts.
    if (index > 0) {
        recoveryBacklog.erase(recoveryBacklog.begin(), recoveryBacklog.begin() + index);
        persistBestEffort();
    }
}

bool PendingPostService::persist() const
{
    if (storePath.isEmpty()) {
        return false;
    }

    const QFileInfo info(storePath);
    if (!QDir().mkpath(info.absolutePath())) {
        return false;
    }

#ifdef Q_OS_UNIX
    if (!QFile::setPermissions(info.absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
        return false;
#endif
    if (order.isEmpty() && recoveryBacklog.isEmpty()) {
        return !QFileInfo::exists(storePath) || QFile::remove(storePath);
    }

    QJsonArray array;
    for (const QJsonObject& recovered : recoveryBacklog) {
        array.push_back(recovered);
    }
    for (const QString& id : order) {
        const PendingPost* post = pendingPost(id);
        if (!post) {
            continue;
        }
        QJsonArray fileIds;
        QJsonArray attachmentPaths;
        for (const PendingAttachment& attachment : post->attachments) {
            fileIds.push_back(attachment.fileId);
            attachmentPaths.push_back(attachment.path);
        }
        array.push_back(QJsonObject {
            {QStringLiteral("pending_post_id"), post->pendingPostId},
            {QStringLiteral("channel_id"), post->channelId},
            {QStringLiteral("root_id"), post->rootId},
            {QStringLiteral("message"), post->wireMessage},
            {QStringLiteral("props"), post->props},
            {QStringLiteral("metadata"), post->metadata},
            {QStringLiteral("file_ids"), fileIds},
            {QStringLiteral("attachment_paths"), attachmentPaths},
            {QStringLiteral("created_at"),
             QJsonValue::fromVariant(post->createdAt)},
        });
    }

    QSaveFile file(storePath);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QJsonDocument document(QJsonObject {
        {QStringLiteral("version"), 2},
        {QStringLiteral("posts"), array},
    });
#ifdef Q_OS_UNIX
    if (!file.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return false;
#endif
    const auto bytes = document.toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

} // namespace Mattermost
