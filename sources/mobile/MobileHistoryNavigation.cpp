// SPDX-License-Identifier: MIT
#include "MobileController.h"

#include <QScopedValueRollback>

#include "backend/AccountManager.h"
#include "backend/Storage.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendPost.h"

namespace Mattermost {

using Location = ViewNavigationSession::Location;

ViewNavigationSession* MobileController::historySession() const
{
    return _account ? _manager.viewSession(_manager.activeViewId()) : nullptr;
}

Location MobileController::currentHistoryLocation() const
{
    Location location;
    if (!_account)
        return location;
    location.accountId = accountId();
    location.teamContextId = _composerTeamContext;
    if (_channel) {
        location.channelId = channelId();
        location.rootId = _rootId;
    } else {
        switch (_collection.mode()) {
        case MobileCollectionModel::Saved: location.kind = Location::Kind::Saved; break;
        case MobileCollectionModel::Drafts: location.kind = Location::Kind::Drafts; break;
        case MobileCollectionModel::RecentMentions: location.kind = Location::Kind::RecentMentions; break;
        case MobileCollectionModel::Search:
            location.kind = Location::Kind::Search;
            location.searchTerms = _collection.searchTerms();
            location.searchTeamId = _collection.searchTeamId();
            break;
        case MobileCollectionModel::Pinned:
            location.kind = Location::Kind::Pinned;
            location.channelId = _collection.pinnedChannelId();
            break;
        default:
            location.kind = Location::Kind::ChannelList;
            location.queueMode = _queueMode;
            break;
        }
    }
    return location;
}

void MobileController::recordHistoryLocation()
{
    if (_replayingHistory)
        return;
    if (auto* session = historySession()) {
        auto location = currentHistoryLocation();
        if (location.sameDestination(session->currentLocation())) {
            saveHistoryLocation();
        } else {
            session->recordVisit(location);
        }
        emit historyChanged();
    }
}

void MobileController::saveHistoryLocation()
{
    if (_replayingHistory)
        return;
    auto* session = historySession();
    if (!session)
        return;
    if (_channel)
        saveViewportBookmark();
    const auto location = currentHistoryLocation();
    if (!session->currentLocation().sameDestination(location))
        return;
    auto updated = session->currentLocation();
    updated.teamContextId = location.teamContextId;
    updated.searchTerms = location.searchTerms;
    updated.searchTeamId = location.searchTeamId;
    updated.queueMode = location.queueMode;
    session->updateCurrentBookmark(updated);
}

bool MobileController::canHistoryBack() const
{
    auto* session = historySession();
    return session && session->canGoBack() && !_draftSession.recovered();
}

bool MobileController::canHistoryForward() const
{
    auto* session = historySession();
    return session && session->canGoForward() && !_draftSession.recovered();
}

bool MobileController::historyLocationAvailable(const Location& location) const
{
    auto* session = historySession();
    if (!location.valid() || !session || !session->allowsAccount(location.accountId))
        return false;
    auto* owner = _manager.account(location.accountId);
    if (!owner || !owner->record())
        return false;
    if (location.kind == Location::Kind::Search && !location.searchTeamId.isEmpty()) {
        const auto* team = owner->storage()->getTeamById(location.searchTeamId);
        return team && !team->delete_at;
    }
    if (!location.isChat() && location.kind != Location::Kind::Pinned)
        return true;
    const auto* channel = owner->storage()->getChannelById(location.channelId);
    if (!channel || channel->delete_at || owner->storage()->channelMembershipUnconfirmed(location.channelId))
        return false;
    if (!location.rootId.isEmpty()) {
        const auto* root = channel->postIdToPost.value(location.rootId, nullptr);
        if (root)
            return root->root_id.isEmpty() && !root->isDeleted && !root->hidden;
        return owner->posts().online();
    }
    return true;
}

bool MobileController::historyLocationGone(const Location& location) const
{
    auto* session = historySession();
    auto* owner = _manager.account(location.accountId);
    const auto* channel = owner && (location.isChat() || location.kind == Location::Kind::Pinned)
        ? owner->storage()->getChannelById(location.channelId) : nullptr;
    const auto* root = channel && !location.rootId.isEmpty()
        ? channel->postIdToPost.value(location.rootId, nullptr) : nullptr;
    return !location.valid() || !owner || !owner->record() || !session
        || !session->allowsAccount(location.accountId)
        || (channel && channel->delete_at)
        || (root && (root->isDeleted || root->hidden || !root->root_id.isEmpty()));
}

QString MobileController::historySwipeTitle(bool forward) const
{
    auto* session = historySession();
    if (!session || _draftSession.recovered())
        return {};
    const auto snapshot = session->snapshot();
    const auto& entries = forward ? snapshot.forward : snapshot.back;
    for (auto it = entries.crbegin(); it != entries.crend(); ++it) {
        const auto& location = *it;
        if (!historyLocationAvailable(location)) {
            if (historyLocationGone(location))
                continue;
            return {}; // Temporarily unavailable, just like historyStep().
        }
        switch (location.kind) {
        case Location::Kind::Chat:
            return conversationTitle(*_manager.account(location.accountId)->storage()
                ->getChannelById(location.channelId), location.rootId);
        case Location::Kind::ChannelList: {
            if (location.queueMode != 0)
                return tr("Activity");
            const auto keys = sidebarTeamKeys();
            const int position = keys.indexOf({location.accountId, location.teamContextId});
            const auto title = sidebarTeamTitleForKey({location.accountId, location.teamContextId});
            if (title.isEmpty())
                return tr("Conversations");
            return keys.size() > 1 && position >= 0
                ? title + QStringLiteral("  ·  %1/%2").arg(position + 1).arg(keys.size()) : title;
        }
        case Location::Kind::Saved: return MobileCollectionModel::titleForMode(MobileCollectionModel::Saved);
        case Location::Kind::Drafts: return MobileCollectionModel::titleForMode(MobileCollectionModel::Drafts);
        case Location::Kind::RecentMentions: return MobileCollectionModel::titleForMode(MobileCollectionModel::RecentMentions);
        case Location::Kind::Search: return MobileCollectionModel::titleForMode(MobileCollectionModel::Search);
        case Location::Kind::Pinned: return MobileCollectionModel::titleForMode(MobileCollectionModel::Pinned);
        }
    }
    return {};
}

bool MobileController::presentHistoryLocation(const Location& location)
{
    if (!historyLocationAvailable(location))
        return false;
    cancelPendingNavigation();
    if (!bindVisibleAccount(location.accountId))
        return false;
    _composerTeamContext = location.teamContextId;
    synchronizeSidebarTeam();
    if (location.isChat()) {
        // The source and bookmark restoration are the ordinary navigation
        // path, not another history-specific timeline implementation.
        closeCollection();
        const bool same = channelId() == location.channelId && _rootId == location.rootId;
        openConversation(location.channelId, location.rootId, EntryPosition::History);
        if (same) {
            cancelViewportRestore();
            if (location.viewportAnchor)
                restoreViewportBookmark(*location.viewportAnchor);
            else
                activeTimeline().jumpToEnd();
        }
        return channelId() == location.channelId && _rootId == location.rootId;
    }
    closeChannel();
    closeCollection();
    setStatus({});
    switch (location.kind) {
    case Location::Kind::ChannelList:
        setQueueMode(location.queueMode);
        break;
    case Location::Kind::Pinned:
        if (auto* channel = _account->storage()->getChannelById(location.channelId))
            _collection.openPinned(*_account, *channel);
        else
            return false;
        break;
    case Location::Kind::Saved: _collection.open(*_account, MobileCollectionModel::Saved); break;
    case Location::Kind::Drafts: _collection.open(*_account, MobileCollectionModel::Drafts); break;
    case Location::Kind::RecentMentions: _collection.open(*_account, MobileCollectionModel::RecentMentions); break;
    case Location::Kind::Search:
        if (!location.searchTeamId.isEmpty() && !_account->storage()->getTeamById(location.searchTeamId))
            return false;
        _collection.open(*_account, MobileCollectionModel::Search, location.searchTerms, location.searchTeamId);
        break;
    default: return false;
    }
    return true;
}

bool MobileController::historyStep(bool forward)
{
    auto* session = historySession();
    if (!session || _replayingHistory || busy() || voiceBusy() || importingFiles() || _draftSession.recovered())
        return false;
    saveHistoryLocation();
    // Discard inaccessible destinations (removed account/channel/thread)
    // without committing a cursor move to an invisible destination.
    auto snapshot = session->snapshot();
    auto& entries = forward ? snapshot.forward : snapshot.back;
    const auto oldSize = entries.size();
    while (!entries.isEmpty() && !historyLocationAvailable(entries.last())) {
        if (!historyLocationGone(entries.last()))
            break; // A cold/offline destination may become available again.
        entries.removeLast();
    }
    if (entries.size() != oldSize && !session->restoreSnapshot(snapshot))
        return false;
    if (entries.isEmpty() || !historyLocationAvailable(entries.last())) {
        if (!entries.isEmpty())
            setStatus(tr("History destination is not currently available."));
        emit historyChanged();
        return false;
    }
    const QScopedValueRollback<bool> replay(_replayingHistory, true);
    const auto location = forward ? session->goForward() : session->goBack();
    if (!location)
        return false;
    if (!presentHistoryLocation(*location)) {
        // Do not turn a failed presentation into a successful cursor move.
        session->restoreSnapshot(snapshot);
        emit historyChanged();
        return false;
    }
    emit historyChanged();
    return true;
}

bool MobileController::historyBack() { return historyStep(false); }
bool MobileController::historyForward() { return historyStep(true); }

void MobileController::back()
{
    cancelPendingNavigation();
    setStatus({});
    saveHistoryLocation();
    auto* session = historySession();
    // On mobile the sidebar and collections occupy the whole screen. Return
    // to the actual entry that launched the content, not a synthesized
    // parent channel (notably when opening a thread directly from a queue).
    // Search is a child destination of its launching conversation, including
    // a thread. Ordinary chat-to-chat navigation retains parent Back behavior;
    // chronological chat switching is available via title swipes.
    if (session && !_draftSession.recovered()
        && (_channel || _collection.mode() != MobileCollectionModel::None)
        && session->currentLocation().sameDestination(currentHistoryLocation())) {
        const auto snapshot = session->snapshot();
        if (!snapshot.back.isEmpty()) {
            const auto& previous = snapshot.back.last();
            const bool thread = _channel && !_rootId.isEmpty();
            if (thread || !previous.isChat() || _collection.mode() == MobileCollectionModel::Search) {
                if (historyBack())
                    return;
                // Do not open an unrelated parent if a recorded predecessor
                // is temporarily unavailable. The user can retry Back.
                if (!historyLocationGone(previous))
                    return;
            }
        }
    }
    const QScopedValueRollback<bool> replay(_replayingHistory, true);
    // Fallback for a missing history origin and ordinary parent navigation.
    if (_channel && _draftSession.recovered())
        closeChannel();
    else if (_channel && !_rootId.isEmpty())
        openChannel(channelId());
    else if (_channelContext)
        closeChannel();
    else if (_collection.mode() != MobileCollectionModel::None) {
        const auto returnChannel = _collection.pinnedChannelId();
        closeCollection();
        if (!returnChannel.isEmpty())
            openChannel(returnChannel);
    } else {
        bindAccount(nullptr);
    }
    if (session && _account) {
        auto parent = currentHistoryLocation();
        const auto snapshot = session->snapshot();
        if (parent.isChat()) {
            for (auto it = snapshot.back.crbegin(); it != snapshot.back.crend(); ++it) {
                if (it->sameDestination(parent)) {
                    parent.viewportAnchor = it->viewportAnchor;
                    parent.postId = it->postId;
                    break;
                }
            }
        }
        session->returnTo(parent);
    }
    emit historyChanged();
}

} // namespace Mattermost
