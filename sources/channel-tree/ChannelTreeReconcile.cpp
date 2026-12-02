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

#include "VirtualDestinationBlock.h"
#include "SidebarTeamProjection.h"
#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"
#include "chat-area/ChatArea.h"
#include "channel-tree/ChannelIcons.h"

namespace Mattermost {
namespace {

QString categoryDisplayName(const SidebarCategory& category)
{
    if (!category.displayName.isEmpty()) {
        return category.displayName;
    }
    if (category.type == QStringLiteral("favorites")) {
        return QStringLiteral("Favorites");
    }
    if (category.type == QStringLiteral("channels")) {
        return QStringLiteral("Channels");
    }
    if (category.type == QStringLiteral("direct_messages")) {
        return QStringLiteral("Direct Messages");
    }
    return QStringLiteral("Category");
}

SidebarTreeNode* findChannelChild(SidebarTreeNode* category, const QString& channelId)
{
    if (!category) {
        return nullptr;
    }
    for (int i = 0; i < category->childCount(); ++i) {
        SidebarTreeNode* row = category->childNode(i);
        if (row && row->data(SidebarItem::KindRole).toInt() == SidebarItem::Channel
            && row->data(SidebarItem::IdRole).toString() == channelId) {
            return row;
        }
    }
    return nullptr;
}

SidebarTreeNode* findVirtualChild(SidebarTreeNode* parent, int destination)
{
    if (!parent) {
        return nullptr;
    }
    for (int i = 0; i < parent->childCount(); ++i) {
        SidebarTreeNode* row = parent->childNode(i);
        if (row && row->data(SidebarItem::KindRole).toInt() == SidebarItem::VirtualDestination
            && row->data(SidebarItem::DestinationRole).toInt() == destination) {
            return row;
        }
    }
    return nullptr;
}

void moveChild(SidebarTreeNode& parent, SidebarTreeNode* child, int index)
{
    if (!child || child->parentNode() != &parent) {
        return;
    }
    const int current = parent.indexOfChild(child);
    if (current < 0 || current == index) {
        return;
    }
    parent.insertChild(index, child);
}

} // namespace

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

    // Virtual destinations are a local presentation block, not Mattermost
    // categories. Keep exactly one stable row for each destination directly
    // under the team and ahead of every server-owned category.
    for (int childIndex = teamItem.childCount() - 1; childIndex >= 0; --childIndex) {
        SidebarTreeNode* row = teamItem.childNode(childIndex);
        if (!row || row->data(ItemKindRole).toInt() != VirtualDestinationItemKind) {
            continue;
        }
        if (!VirtualDestinationBlock::contains(
                row->data(ItemDestinationRole).toInt())) {
            destroySidebarRow(teamItem.takeChild(childIndex));
        }
    }

    int destinationIndex = 0;
    for (const int destination : VirtualDestinationBlock::Destinations) {
        SidebarTreeNode* row = findVirtualChild(&teamItem, destination);
        if (!row) {
            switch (destination) {
            case SidebarItem::PersonalDestination:
                row = createPersonalItem(teamItem, teamItem);
                break;
            case SidebarItem::SavedDestination:
                row = createSavedItem(teamItem, teamItem);
                break;
            case SidebarItem::DraftsDestination:
                row = createDraftsItem(teamItem, teamItem);
                break;
            case SidebarItem::RecentMentionsDestination:
                row = createRecentMentionsItem(teamItem, teamItem);
                break;
            default:
                break;
            }
        }
        if (!row) {
            continue;
        }

        // Defensive de-duplication keeps reconciliation idempotent even after a
        // partially applied older implementation or a malformed local tree.
        for (int i = teamItem.childCount() - 1; i >= 0; --i) {
            SidebarTreeNode* candidate = teamItem.childNode(i);
            if (candidate == row || !candidate
                || candidate->data(ItemKindRole).toInt()
                    != VirtualDestinationItemKind
                || candidate->data(ItemDestinationRole).toInt()
                    != destination) {
                continue;
            }
            destroySidebarRow(teamItem.takeChild(i));
        }
        moveChild(teamItem, row, destinationIndex++);
    }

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

    QMap<QString, SidebarTreeNode*> categories;
    for (int i = 0; i < teamItem.childCount(); ++i) {
        SidebarTreeNode* category = teamItem.childNode(i);
        if (!category || category->data(ItemKindRole).toInt() != CategoryItemKind) {
            continue;
        }
        categories.insert(category->data(ItemIdRole).toString(), category);
    }

    // Rows which no longer belong to their current category are reusable. Keep
    // them alive so a server-side move preserves the SidebarTreeNode and ChatArea.
    QMap<QString, QList<SidebarTreeNode*>> movableChannels;
    for (auto it = categories.cbegin(); it != categories.cend(); ++it) {
        QSet<QString> desired;
        const QStringList desiredIds = projection.channelIds.value(it.key());
        for (const QString& id : desiredIds) {
            desired.insert(id);
        }
        SidebarTreeNode* category = it.value();
        for (int row = 0; category && row < category->childCount(); ++row) {
            SidebarTreeNode* child = category->childNode(row);
            if (!child || child->data(ItemKindRole).toInt() != ChannelItemKind) {
                continue;
            }
            const QString channelId = child->data(ItemIdRole).toString();
            if (!desired.contains(channelId)) {
                movableChannels[channelId].push_back(child);
            }
        }
    }

    struct ActiveCategory {
        SidebarTreeNode* item = nullptr;
        const SidebarCategory* category = nullptr;
        int desiredRows = 0;
    };
    QVector<ActiveCategory> active;

    const int categoryStart = VirtualDestinationBlock::size();
    int categoryIndex = 0;
    for (const QString& categoryId : projection.categoryOrder) {
        const SidebarCategory* category = state.category(categoryId);

        SidebarTreeNode* categoryItem = categories.value(categoryId, nullptr);
        if (!categoryItem) {
            categoryItem = createCategoryItem(
                teamItem, category->id, categoryDisplayName(*category), category->collapsed);
            categories.insert(categoryId, categoryItem);
        }

        const int desiredIndex = categoryStart + categoryIndex;
        const int currentIndex = teamItem.indexOfChild(categoryItem);
        if (currentIndex >= 0 && currentIndex != desiredIndex) {
            teamItem.insertChild(desiredIndex, categoryItem);
        }
        categoryItem->setText(categoryDisplayName(*category));
        categoryItem->setData(ItemTeamIdRole, teamId);
        // Both controls are paint-only accessories in the existing row.
        // Keep the quick + for Channels/DMs; every server category also gets
        // a menu button in the adjacent slot, without changing row height.
        const bool quickAdd = category->type == QLatin1String("channels")
            || category->type == QLatin1String("direct_messages");
        categoryItem->setData(SidebarItem::CategoryActionRole, quickAdd);
        categoryItem->setData(SidebarItem::CategoryMenuRole, true);
        categoryItem->setData(SidebarItem::MutedRole, category->muted);
        setNodeExpanded(categoryItem, !category->collapsed);

        active.push_back(ActiveCategory {categoryItem, category, 0});
        ++categoryIndex;
    }

    // Place every desired channel row first. Surplus rows are only destroyed
    // after all categories had a chance to claim them.
    for (ActiveCategory& entry : active) {
        SidebarTreeNode* categoryItem = entry.item;
        int rowIndex = 0;
        const auto matches = projection.searchMatches.constFind(entry.category->id);
        for (const QString& channelId : projection.channelIds.value(entry.category->id)) {
            BackendChannel* channel = storage.getChannelById(channelId);
            if (!channel) {
                continue;
            }

            SidebarTreeNode* row = findChannelChild(categoryItem, channelId);
            if (!row) {
                auto& candidates = movableChannels[channelId];
                while (!candidates.isEmpty() && !row) {
                    SidebarTreeNode* candidate = candidates.takeFirst();
                    if (!candidate || !candidate->parentNode()) {
                        continue;
                    }
                    SidebarTreeNode* oldParent = candidate->parentNode();
                    const int oldIndex = oldParent->indexOfChild(candidate);
                    if (oldIndex >= 0) {
                        categoryItem->insertChild(rowIndex, candidate);
                        row = candidate;
                    }
                }
            }
            if (!row) {
                row = createChannelItem(accountId, &teamItem, *categoryItem, *channel);
                if (!row) continue;
            }
            // Conversion preserves the channel ID, so a reused GM row must
            // adopt the private-channel presentation rather than its old icon.
            if (row->data(SidebarItem::ChannelTypeRole).toInt() != channel->type) {
                updateChannelLabel(*row, *channel, channel->display_name);
            }
            // Only mutate the affected row role when category mute changed;
            // no model reset, no wholesale ChatArea rebuild.
            const bool muted = sidebar.isChannelMuted(channelId);
            if (row->data(SidebarItem::MutedRole).toBool() != muted) {
                row->setData(ItemMutedRole, muted);
            }
            moveChild(*categoryItem, row, rowIndex++);
            const bool excluded = matches != projection.searchMatches.cend() && !matches->contains(channelId);
            if (row->data(SidebarItem::ConversationSearchExcludedRole).toBool() != excluded) {
                row->setData(SidebarItem::ConversationSearchExcludedRole, excluded);
                setNodeHidden(row, excluded);
            } else if (excluded) {
                setNodeHidden(row, true);
            }
        }
        entry.desiredRows = rowIndex;
    }

    for (const ActiveCategory& entry : active) {
        while (entry.item->childCount() > entry.desiredRows) {
            SidebarTreeNode* extra = entry.item->takeChild(entry.desiredRows);
            destroySidebarRow(extra);
        }
    }

    // Active categories now occupy the exact range after the fixed local block.
    // Anything trailing that range is stale server state and must not be allowed
    // to consume or reorder the local destinations.
    const int firstStaleIndex = categoryStart + static_cast<int>(active.size());
    while (teamItem.childCount() > firstStaleIndex) {
        SidebarTreeNode* stale = teamItem.takeChild(firstStaleIndex);
        if (!stale) {
            continue;
        }
        if (stale->data(ItemKindRole).toInt() == CategoryItemKind) {
            while (stale->childCount() > 0) {
                destroySidebarRow(stale->takeChild(0));
            }
            delete stale;
        } else {
            destroySidebarRow(stale);
        }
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
            const QString teamId = page->teamContextId();
            const ScopedId pageKey {page->account()->id(), channelId};
            for (SidebarTreeNode* row : channelToItemMap.value(pageKey)) {
                if (row->data(ItemTeamIdRole).toString() == teamId
                    && row->data(ItemAccountIdRole).toString() == pageKey.first) {
                    restored = row;
                    break;
                }
            }
            if (!restored) {
                SidebarTreeNode* personal = personalItemForTeam(teamId, pageKey.first);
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
