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
#include "SidebarTeamProjection.h"
#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"
#include "chat-area/ChatArea.h"
#include "channel-tree/ChannelIcons.h"

namespace Mattermost {

void ChannelTree::flushDeferredSidebarReconciles()
{
    if (sidebarDragActive) {
        return;
    }
    if (pendingSidebarReconcileTeams.isEmpty()
        && pendingSidebarRefreshTeams.isEmpty()
        && pendingStoredChannelOpens.isEmpty()) {
        return;
    }

    const QSet<ScopedId> pendingReconciles = pendingSidebarReconcileTeams;
    const QSet<ScopedId> pendingRefreshes = pendingSidebarRefreshTeams;
    const QSet<ScopedId> pendingOpens = pendingStoredChannelOpens;
    pendingSidebarReconcileTeams.clear();
    pendingSidebarRefreshTeams.clear();
    pendingStoredChannelOpens.clear();

    for (const ScopedId& teamKey : pendingReconciles) {
        const auto context = sidebarContext(teamKey.first);
        SidebarTreeNode* teamItem = teamToItemMap.value(teamKey, nullptr);
        if (!context.model || !teamItem || !context.storage)
            continue;
        if (const auto* state = context.model->teamState(teamKey.second))
            reconcileTeamSidebar(context.accountId, *context.model, *teamItem, *state);
    }

    // Membership changes during a drag are applied after the drag releases
    // the affected rows.
    for (const ScopedId& teamKey : pendingRefreshes)
        refreshSidebarTeam(teamKey);

    // Programmatic materialization can also create rows directly. Resume it
    // only after the drag-owned tree structure has been released.
    for (const ScopedId& channelKey : pendingOpens)
        openStoredChannelForAccount(channelKey.second, channelKey.first);
}

void ChannelTree::destroySidebarRow(SidebarTreeNode* item)
{
    if (!item) {
        return;
    }

    const int kind = item->data(ItemKindRole).toInt();
    if (kind == ChannelItemKind) {
        removeChannelToItem(item->data(ItemIdRole).toString(), item);
    }

    delete item;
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
        pendingSidebarReconcileTeams.insert({accountId, teamId});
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

    BackendChannel* personalChannel = storage.loginUser
        ? storage.getDirectChannelByUserId(storage.loginUser->id) : nullptr;

    const auto* current = currentChannelFor(storage);
    const auto projection = projectSidebarTeam(
        state, _visibleAccountRootIds.size() > 1, sidebar.conversationSearchActive(),
        personalChannel ? personalChannel->id : QString(),
        [&sidebar, current](const SidebarCategory& category, bool applySearch) {
            return sidebar.visibleChannelIds(category, applySearch, current);
        },
        [&storage](const QString& id) {
            const auto* channel = storage.getChannelById(id);
            return channel && (channel->type == BackendChannel::directChannel
                               || channel->type == BackendChannel::groupChannel);
        });

    SidebarTeamReconcileInput input;
    input.destinationLabels = {
        {SidebarItem::PersonalDestination, tr("Personal")},
        {SidebarItem::SavedDestination, tr("Saved")},
        {SidebarItem::DraftsDestination, tr("Drafts")},
        {SidebarItem::RecentMentionsDestination, tr("Recent Mentions")},
    };
    input.personalChannelId = personalChannel ? personalChannel->id : QString();
    input.personalChannelType = BackendChannel::directChannel;
    if (storage.loginUser)
        input.personalPresence = storage.loginUser->status;
    input.channel = [&storage, &sidebar](const QString& channelId) -> std::optional<SidebarChannelData> {
        if (const auto* channel = storage.getChannelById(channelId))
            return channelRowData(*channel, sidebar);
        return std::nullopt;
    };

    const auto changes = reconcileSidebarTeam(teamItem, state, projection, input,
        [this](SidebarTreeNode& row) {
            if (row.data(ItemKindRole).toInt() == ChannelItemKind)
                removeChannelToItem(row.data(ItemIdRole).toString(), &row);
        });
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
    for (auto* row : changes.typeChanged) {
        const int type = row->data(ItemChannelTypeRole).toInt();
        if (type != BackendChannel::directChannel)
            row->setData(Qt::DecorationRole, ChannelIcons::conversation(type));
    }
    for (auto* row : changes.searchVisibilityChanged)
        setNodeHidden(row, row->data(SidebarItem::ConversationSearchExcludedRole).toBool());
    for (int i = 0; i < teamItem.childCount(); ++i) {
        auto* row = teamItem.childNode(i);
        if (row->data(ItemKindRole).toInt() == CategoryItemKind)
            setNodeExpanded(row, !row->data(SidebarItem::CategoryCollapsedRole).toBool());
    }

    setNodeExpanded(&teamItem, true);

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
            for (SidebarTreeNode* row : channelToItemMap.value(pageKey)) {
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

    const bool select = restored && (previouslySelected || !previouslyCurrent);
    if (restored != currentItem() || (restored && isNodeSelected(restored) != select)) {
        const auto command = select ? QItemSelectionModel::ClearAndSelect
            : (restored ? QItemSelectionModel::Deselect : QItemSelectionModel::Clear);
        setCurrentItem(restored, 0, command);
    }
}

} // namespace Mattermost
