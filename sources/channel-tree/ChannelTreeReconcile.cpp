/**
 * @file ChannelTreeReconcile.cpp
 * @brief Incremental reconciliation of the server sidebar with the live tree.
 */

#include "ChannelTree.h"

#include <QItemSelectionModel>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSet>
#include <QSignalBlocker>

#include "SidebarTeamReconcile.h"
#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "chat-area/ChatArea.h"

namespace Mattermost {

void ChannelTree::flushDeferredSidebarReconciles()
{
    if (sidebarDragActive) {
        return;
    }
    const auto pending = deferredChanges.take();

    // A leave arrives before Storage erases the object. Resolve it against
    // the latest canonical state, including when the transport is offline.
    for (const auto& key : pending.channelLeaves) {
        const auto context = sidebarContext(key.first);
        if (!context.storage || !context.storage->getChannelById(key.second))
            handleChannelLeaveForAccount(key.first, key.second);
    }

    QSet<QString> synchronizedAccounts;
    for (const auto& id : pending.accountSnapshots) {
        if (backendForAccount(id)) {
            synchronizeAccountSidebar(id);
            synchronizedAccounts.insert(id);
        }
    }

    for (auto it = pending.teamReconciles.cbegin(); it != pending.teamReconciles.cend(); ++it) {
        const auto& teamKey = it.key();
        if (synchronizedAccounts.contains(teamKey.first))
            continue;
        const auto context = sidebarContext(teamKey.first);
        auto* teamItem = sidebarModel()->teamRows().value(teamKey, nullptr);
        if (!context.model || !teamItem || !context.storage
            || !context.storage->getTeamById(teamKey.second))
            continue;
        if (const auto* state = context.model->teamState(teamKey.second)) {
            reconcileTeamSidebar(context.accountId, *context.model, *teamItem, *state);
            if (it.value())
                emit teamSidebarPopulated(teamKey.second);
        }
    }

    for (const auto& teamKey : pending.teamRefreshes)
        refreshSidebarTeam(teamKey);
    if (pending.mergedRefresh)
        refreshMergedConversations();

    // Navigation already happened. Only project the currently visible page.
    if (!pending.channelOpens.isEmpty()) {
        if (auto* page = getCurrentPage())
            selectChannelForAccount(page->getChannel().id, page->account()->id());
        else {
            const auto& key = pending.channelOpens.constLast();
            selectChannelForAccount(key.second, key.first);
        }
    }
}

void ChannelTree::reconcileTeamSidebar(Backend& backend, SidebarTreeNode& teamItem,
                                       const SidebarTeamState& state)
{
    const QString accountId = accountIdForBackend(&backend);
    const auto context = sidebarContext(accountId);
    if (context.model && context.storage
        && teamItem.data(ItemAccountIdRole).toString() == accountId)
        reconcileTeamSidebar(accountId, *context.model, teamItem, state);
}

void ChannelTree::reconcileTeamSidebar(const QString& accountId, ConversationsManager& sidebar,
                                       SidebarTreeNode& teamItem, const SidebarTeamState& state)
{
    const auto context = sidebarContext(accountId);
    if (!context.storage || context.model != &sidebar)
        return;
    auto& storage = *context.storage;
    const QString teamId = teamItem.data(ItemTeamIdRole).toString();
    // A live QDrag owns the tree structure until it finishes. Reconciliation
    // during a drag would unhide/reparent the real source item underneath the
    // drag pixmap, producing a visible duplicate and invalidating gap anchors.
    // ConversationsManager still receives network state normally; coalesce structural
    // updates per team and apply only the newest state once the drag finishes.
    if (sidebarDragActive) {
        deferredChanges.reconcileTeam({accountId, teamId});
        return;
    }

    resetDragVisuals(false);

    // Removing stale rows can temporarily invalidate Qt's current index. Without an atomic reconciliation Qt may select a nearby
    // row and emit currentItemChanged, which is *navigation* in ChannelTree.
    // Capture the semantic selection and suppress those intermediate signals.
    // Re-establish the same selection before exposing the updated tree.
    const SidebarTreeNode* previouslyCurrent = currentItem();
    const int previousKind = previouslyCurrent
        ? previouslyCurrent->data(ItemKindRole).toInt() : UnknownItem;
    const QString previousId = previouslyCurrent
        ? previouslyCurrent->data(ItemIdRole).toString() : QString();
    const QString previousAccountId = previouslyCurrent
        ? previouslyCurrent->data(ItemAccountIdRole).toString() : QString();
    const QString previousTeamId = previouslyCurrent
        ? previouslyCurrent->data(ItemTeamIdRole).toString() : QString();
    const QString previousParentId = previouslyCurrent && previouslyCurrent->parentNode()
        ? previouslyCurrent->parentNode()->data(ItemIdRole).toString() : QString();
    const bool previouslySelected = previouslyCurrent && isNodeSelected(previouslyCurrent);

    const QSignalBlocker suppressTransientSelection(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);

    const auto changes = _sources.reconcileTeam(accountId, teamItem, state,
        _visibleAccountRootIds.size() > 1, currentChannelFor(storage),
        {{SidebarItem::PersonalDestination, tr("Personal")},
         {SidebarItem::SavedDestination, tr("Saved")},
         {SidebarItem::DraftsDestination, tr("Drafts")},
         {SidebarItem::RecentMentionsDestination, tr("Recent Mentions")}});
    for (auto* row : changes.created) {
        switch (row->data(ItemKindRole).toInt()) {
        case ChannelItemKind:
            if (auto* channel = storage.getChannelById(row->data(ItemIdRole).toString()))
                decorateChannelItem(*row, *channel);
            break;
        case CategoryItemKind: {
            QFont bold;
            bold.setBold(true);
            row->setData(Qt::FontRole, bold);
            break;
        }
        case VirtualDestinationItemKind:
            decorateVirtualDestination(*row);
            break;
        default:
            break;
        }
    }
    for (auto* row : changes.searchVisibilityChanged)
        setNodeHidden(row, row->data(SidebarItem::ConversationSearchExcludedRole).toBool());
    for (int i = 0; i < teamItem.childCount(); ++i) {
        auto* row = teamItem.childNode(i);
        if (row->data(ItemKindRole).toInt() == CategoryItemKind)
            setNodeExpanded(row, branchExpandedForPresentation(*row));
        else if (row->data(ItemKindRole).toInt() == VirtualDestinationItemKind)
            setNodeHidden(row, true);
    }

    setNodeExpanded(&teamItem, !SidebarChannelSources::branchCollapsed(_accountManager, teamItem));

    // Reconcile can move (or replace) the current row. Qt sometimes advances
    // the selection to an adjacent item while the old row is detached. Restore
    // by semantic identity, preferring the exact surviving item when a channel
    // is represented in more than one sidebar category. Never navigate here.
    SidebarTreeNode* restored = currentItem();
    if (restored != previouslyCurrent
        || (restored && (restored->data(ItemKindRole).toInt() != previousKind
                        || restored->data(ItemIdRole).toString() != previousId
                        || restored->data(ItemAccountIdRole).toString()
                           != previousAccountId))) {
        restored = nullptr;
    }
    SidebarTreeNode* matchingParent = nullptr;
    SidebarTreeNode* matchingTeam = nullptr;
    SidebarTreeNode* firstMatch = nullptr;
    if (!restored && previouslyCurrent) {
        for (SidebarTreeNode* candidate : allItems()) {
            if (candidate->data(ItemKindRole).toInt() != previousKind
                || candidate->data(ItemIdRole).toString() != previousId
                || candidate->data(ItemAccountIdRole).toString()
                   != previousAccountId) {
                continue;
            }
            if (candidate == previouslyCurrent) {
                restored = candidate;
                break;
            }
            if (!firstMatch) {
                firstMatch = candidate;
            }
            if (candidate->data(ItemTeamIdRole).toString() == previousTeamId) {
                if (!matchingTeam) {
                    matchingTeam = candidate;
                }
                if (candidate->parentNode()
                    && candidate->parentNode()->data(ItemIdRole).toString() == previousParentId) {
                    matchingParent = candidate;
                }
            }
        }
        if (!restored) {
            restored = matchingParent ? matchingParent
                : matchingTeam ? matchingTeam : firstMatch;
        }
    }
    // A previous update may have removed the open chat's row. If that row
    // comes back, project the active conversation onto it without activation.
    if (!restored && !previouslyCurrent) {
        if (ChatArea* page = getCurrentPage()) {
            const QString channelId = page->getChannel().id;
            const QString pageTeamId = page->teamContextId();
            const ScopedId pageKey {page->account()->id(), channelId};
            for (SidebarTreeNode* row : sidebarModel()->channelRows().value(pageKey)) {
                if (row->data(ItemTeamIdRole).toString() == pageTeamId
                    && row->data(ItemAccountIdRole).toString() == pageKey.first) {
                    restored = row;
                    break;
                }
            }
            if (!restored) {
                SidebarTreeNode* personal = personalItemForTeam(pageTeamId, pageKey.first);
                if (personal && personal->data(ItemChannelIdRole).toString() == channelId
                    && personal->data(ItemAccountIdRole).toString() == pageKey.first) {
                    restored = personal;
                }
            }
        }
    }

    if (restored && restored->data(ItemKindRole).toInt() == ChannelItemKind) {
        for (auto* ancestor = restored->parentNode(); ancestor && indexFromItem(ancestor).isValid()
            && indexFromItem(ancestor) != rootIndex(); ancestor = ancestor->parentNode()) {
            if (!isNodeExpanded(ancestor))
                restored = ancestor;
        }
    }
    if (restored && previousKind == CategoryItemKind && getCurrentPage()) {
        projectOpenConversation();
        return;
    }
    const bool select = restored && (previouslySelected || !previouslyCurrent);
    if (restored != currentItem() || (restored && isNodeSelected(restored) != select)) {
        const auto command = select ? QItemSelectionModel::ClearAndSelect
            : (restored ? QItemSelectionModel::Deselect : QItemSelectionModel::Clear);
        setCurrentItem(restored, 0, command);
    }
}

} // namespace Mattermost
