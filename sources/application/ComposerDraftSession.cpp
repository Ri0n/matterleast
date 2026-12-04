// SPDX-License-Identifier: MIT
#include "ComposerDraftSession.h"
#include <QScopedValueRollback>

namespace Mattermost {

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

bool ComposerDraftSession::matches(const DraftEntry& entry) const
{
    return active() && entry.channelId == _channel && entry.rootId == _root
        && entry.recoveryId == _recovery;
}

bool ComposerDraftSession::update(const DraftEntry& entry)
{
    if (!matches(entry))
        return false;
    _emptyQuote = entry.message.isEmpty() && entry.attachmentPaths.isEmpty()
        ? entry.replyToPostId : QString();
    const QScopedValueRollback<bool> updating(_updating, true);
    if (!recovered()) {
        _drafts->updateDraft(_channel, _root, entry.message, entry.replyToPostId, entry.attachmentPaths);
        return true;
    }
    DraftEntry existing;
    if (_drafts->findDraftByKey(entry.key(), existing)) {
        _drafts->updateRecoveredDraft(entry.key(), entry.message, entry.replyToPostId, entry.attachmentPaths);
        return true;
    }
    if (entry.message.isEmpty() && entry.attachmentPaths.isEmpty())
        return true;
    return !_drafts->addRecoveredDraft(_channel, _root, entry.message,
        entry.replyToPostId, entry.attachmentPaths, _recovery).isEmpty();
}

void ComposerDraftSession::flush()
{
    if (active() && !recovered())
        _drafts->flushDraft(_channel, _root);
}

void ComposerDraftSession::discard()
{
    if (!active())
        return;
    const auto entry = snapshot();
    _emptyQuote.clear();
    const QScopedValueRollback<bool> updating(_updating, true);
    if (entry.isRecovered())
        _drafts->removeDraftByKey(entry.key());
    else
        _drafts->removeDraft(_channel, _root);
}

} // namespace Mattermost
