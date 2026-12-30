// SPDX-License-Identifier: MIT
#include "ComposerDraftSession.h"
#include <QFileInfo>
#include "backend/PostLengthPolicy.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include <QScopeGuard>
#include <utility>
#include "backend/PendingPostService.h"
#include "backend/PostCreateService.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

QString ComposerDraftSession::deliveryError(BackendChannel& channel, const QString& message,
                                            const QString& replyTo, int maxSize)
{
    QString wire = message;
    if (!replyTo.isEmpty()) {
        if (const auto* quoted = channel.postIdToPost.value(replyTo, nullptr))
            wire.prepend(QuotedReplyFormat::buildFallback(quoted->id, quoted->serverAuthorName(),
                                                         quoted->message, !quoted->files.empty()));
    }
    // Local image placeholders can be longer than their server URLs.
    // PostCreateService validates the resolved body after upload.
    if (!LocalAttachmentMarkdown::imageReferences(wire).isEmpty())
        return {};
    return PostLengthPolicy::deliveryError(wire, maxSize);
}

void ComposerDraftSession::bind(DraftService& drafts, const QString& channel, const QString& root)
{
    if (_drafts != &drafts) {
        clear();
        _drafts = &drafts;
    }
    setConversation(channel, root);
}

void ComposerDraftSession::setConversation(const QString& channel, const QString& root)
{
    if (_channel == channel && _root == root)
        return;
    _channel = channel;
    _root = root;
    selectOrdinary();
}

void ComposerDraftSession::clear()
{
    _drafts.clear();
    _channel.clear();
    _root.clear();
    selectOrdinary();
}

void ComposerDraftSession::selectOrdinary()
{
    _recovery.clear();
    _emptyQuote.clear();
}

bool ComposerDraftSession::selectDraft(const QString& key, bool recoveredOnly)
{
    DraftEntry entry;
    if (!active() || key.isEmpty() || !_drafts->findDraftByKey(key, entry)
        || (recoveredOnly && !entry.isRecovered()) || entry.channelId != _channel || entry.rootId != _root)
        return false;
    _recovery = entry.recoveryId;
    _emptyQuote.clear();
    return true;
}

DraftEntry ComposerDraftSession::snapshot() const
{
    DraftEntry entry;
    if (!active())
        return entry;
    entry.channelId = _channel;
    entry.rootId = _root;
    entry.recoveryId = _recovery;
    if (recovered())
        _drafts->findDraftByKey(entry.key(), entry);
    else
        _drafts->findDraft(_channel, _root, entry);
    if (entry.message.isEmpty() && entry.attachmentPaths.isEmpty() && entry.replyToPostId.isEmpty())
        entry.replyToPostId = _emptyQuote;
    return entry;
}

QString ComposerDraftSession::key() const
{
    DraftEntry entry;
    entry.channelId = _channel;
    entry.rootId = _root;
    entry.recoveryId = _recovery;
    return entry.key();
}

bool ComposerDraftSession::matches(const DraftEntry& entry) const
{
    return active() && entry.channelId == _channel && entry.rootId == _root
        && entry.recoveryId == _recovery;
}

auto ComposerDraftSession::beginUpdate()
{
    const QPointer<ComposerDraftSession> guard(this);
    const bool previous = std::exchange(_updating, true);
    return qScopeGuard([guard, previous] {
        if (guard)
            guard->_updating = previous;
    });
}

bool ComposerDraftSession::update(const DraftEntry& entry)
{
    if (!matches(entry))
        return false;
    _emptyQuote = entry.message.isEmpty() && entry.attachmentPaths.isEmpty()
        ? entry.replyToPostId : QString();
    const auto updating = beginUpdate();
    if (!recovered()) {
        _drafts->updateDraft(entry.channelId, entry.rootId, entry.message, entry.replyToPostId, entry.attachmentPaths);
        return true;
    }
    DraftEntry existing;
    if (_drafts->findDraftByKey(entry.key(), existing)) {
        _drafts->updateRecoveredDraft(entry.key(), entry.message, entry.replyToPostId, entry.attachmentPaths);
        return true;
    }
    if (entry.message.isEmpty() && entry.attachmentPaths.isEmpty())
        return true;
    return !_drafts->addRecoveredDraft(entry.channelId, entry.rootId, entry.message,
        entry.replyToPostId, entry.attachmentPaths, entry.recoveryId).isEmpty();
}

void ComposerDraftSession::flush()
{
    if (active() && !recovered()) {
        const QString channel = _channel, root = _root;
        _drafts->flushDraft(channel, root);
    }
}

void ComposerDraftSession::discard()
{
    if (!active())
        return;
    const auto entry = snapshot();
    _emptyQuote.clear();
    const auto updating = beginUpdate();
    if (entry.isRecovered())
        _drafts->removeDraftByKey(entry.key());
    else
        _drafts->removeDraft(entry.channelId, entry.rootId);
}

bool ComposerDraftSession::schedule(PostCreateService& service, BackendChannel& channel, DraftEntry entry,
    QList<PendingAttachment> attachments, qint64 targetMillis, QJsonObject metadata,
    std::function<void(bool, const QString&)> callback)
{
    if (!matches(entry) || !_drafts->ownsStorage(channel.storage) || entry.channelId != channel.id
        || !service.scheduledPostsAvailable() || service.isSchedulingDraft(entry.key()))
        return false;
    const auto previous = snapshot();
    if (previous.updateAt != entry.updateAt
        && (previous.message != entry.message || previous.replyToPostId != entry.replyToPostId
            || previous.attachmentPaths != entry.attachmentPaths))
        return false;
    const QPointer<DraftService> drafts(_drafts);
    // Commit the editor snapshot before the async upload/REST path. If a
    // newer local or remote draft wins while in flight, preserve it.
    const QPointer<ComposerDraftSession> guard(this);
    const QPointer<PostCreateService> serviceGuard(&service);
    const QPointer<BackendChannel> channelGuard(&channel);
    if (!update(entry) || !guard || !drafts || !serviceGuard || !channelGuard || !matches(entry))
        return false;
    const auto submitted = snapshot();
    if (submitted.message != entry.message || submitted.replyToPostId != entry.replyToPostId
        || submitted.attachmentPaths != entry.attachmentPaths || submitted.key() != entry.key())
        return false;
    serviceGuard->schedulePost(*channelGuard, submitted, attachments, targetMillis, metadata,
        [drafts, submitted, callback = std::move(callback)](bool success, const QString& error) {
            if (success && drafts) {
                DraftEntry current;
                if (drafts->findDraftByKey(submitted.key(), current)
                    && current.updateAt == submitted.updateAt && current.message == submitted.message
                    && current.replyToPostId == submitted.replyToPostId
                    && current.attachmentPaths == submitted.attachmentPaths)
                    drafts->removeDraftByKey(submitted.key());
            }
            if (callback) callback(success, error);
        });
    return true;
}

ComposerDraftSession::Submission ComposerDraftSession::submit(
    PendingPostService& outbox, BackendChannel& channel, DraftEntry entry,
    const QList<PendingAttachment>& attachments, const QString& pendingId,
    const QJsonObject& metadata, const QString& inlineRoot)
{
    if (!matches(entry) || !outbox.ownsDrafts(*_drafts) || channel.id != entry.channelId)
        return {{}, QObject::tr("The composer destination has changed.")};
    if (outbox.isSchedulingDraft(entry.key()))
        return {{}, QObject::tr("This draft is being scheduled. Wait for the server response.")};
    if (entry.message.trimmed().isEmpty() && attachments.isEmpty())
        return {{}, QObject::tr("Enter a message or attach a file.")};
    for (const auto& attachment : attachments) {
        // Desktop can supply a pre-staged upload or an already uploaded ID.
        // Do not require a local file again once that ownership exists.
        if (attachment.uploadId.isEmpty() && attachment.fileId.isEmpty()) {
            const QFileInfo info(attachment.path);
            if (!info.isFile() || !info.isReadable())
                return {{}, QObject::tr("Attachment is no longer readable. Draft retained.")};
        }
    }

    const QPointer<DraftService> drafts(_drafts);
    const auto previous = snapshot();
    if (previous.updateAt != entry.updateAt
        && (previous.message != entry.message || previous.replyToPostId != entry.replyToPostId
            || previous.attachmentPaths != entry.attachmentPaths))
        return {{}, QObject::tr("The draft has changed. Draft retained.")};
    const QPointer<ComposerDraftSession> guard(this);
    const auto updating = beginUpdate();
    const QString destination = entry.rootId.isEmpty() ? inlineRoot : entry.rootId;
    const auto id = outbox.enqueueMessage(channel, entry.message, attachments, destination,
        entry.replyToPostId, pendingId, destination.isEmpty() ? metadata : QJsonObject{});
    if (id.isEmpty())
        return {{}, QObject::tr("Message could not be queued. Draft retained.")};

    // postAdded is synchronous. Do not remove a different draft if a listener
    // changed the active conversation or updated the selected draft.
    if (guard && drafts && _drafts == drafts && matches(entry)) {
        const auto current = snapshot();
        if (current.updateAt == previous.updateAt && current.message == previous.message
            && current.replyToPostId == previous.replyToPostId
            && current.attachmentPaths == previous.attachmentPaths)
            discard();
    }
    return {id, {}};
}

} // namespace Mattermost
