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

SidebarTreeRow* findChannelChild(SidebarTreeRow* category, const QString& channelId)
{
    if (!category) {
        return nullptr;
    }
    for (int i = 0; i < category->childCount(); ++i) {
        SidebarTreeRow* row = category->child(i);
        if (row && row->data(0, SidebarItem::KindRole).toInt() == SidebarItem::Channel
            && row->data(0, SidebarItem::IdRole).toString() == channelId) {
            return row;
        }
    }
    return nullptr;
}

SidebarTreeRow* findVirtualChild(SidebarTreeRow* parent, int destination)
{
    if (!parent) {
        return nullptr;
    }
    for (int i = 0; i < parent->childCount(); ++i) {
        SidebarTreeRow* row = parent->child(i);
        if (row && row->data(0, SidebarItem::KindRole).toInt() == SidebarItem::VirtualDestination
            && row->data(0, SidebarItem::DestinationRole).toInt() == destination) {
            return row;
        }
    }
    return nullptr;
}

void moveChild(SidebarTreeRow& parent, SidebarTreeRow* child, int index)
{
    if (!child || child->parent() != &parent) {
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
        SidebarTreeRow* teamItem = teamToItemMap.value(teamKey, nullptr);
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

void ChannelTree::destroySidebarRow(SidebarTreeRow* item)
{
    if (!item) {
        return;
    }

    const int kind = item->data(0, ItemKindRole).toInt();
    if (kind == ChannelItemKind) {
        removeChannelToItem(item->data(0, ItemIdRole).toString(), item);
    }

    delete item;
}

void ChannelTree::reconcileTeamSidebar(Backend& backend, SidebarTreeRow& teamItem,
                                       const SidebarTeamState& state)
{
    const QString accountId = accountIdForBackend(&backend);
    const auto context = sidebarContext(accountId);
    if (context.model && context.storage
        && teamItem.data(0, ItemAccountIdRole).toString() == accountId)
        reconcileTeamSidebar(accountId, *context.model, teamItem, state);
}

void ChannelTree::reconcileTeamSidebar(const QString& accountId, ConversationsManager& sidebar,
                                       SidebarTreeRow& teamItem, const SidebarTeamState& state)
{
    const auto context = sidebarContext(accountId);
    if (!context.storage || context.model != &sidebar)
        return;
    auto& storage = *context.storage;
    const QString teamId = teamItem.data(0, ItemTeamIdRole).toString();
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
    const SidebarTreeRow* previouslyCurrent = currentItem();
    const int previousKind = previouslyCurrent
        ? previouslyCurrent->data(0, ItemKindRole).toInt() : UnknownItem;
    const QString previousId = previouslyCurrent
        ? previouslyCurrent->data(0, ItemIdRole).toString() : QString();
    const QString previousAccountId = previouslyCurrent
        ? previouslyCurrent->data(0, ItemAccountIdRole).toString() : QString();
    const QString previousTeamId = previouslyCurrent
        ? previouslyCurrent->data(0, ItemTeamIdRole).toString() : QString();
    const QString previousParentId = previouslyCurrent && previouslyCurrent->parent()
        ? previouslyCurrent->parent()->data(0, ItemIdRole).toString() : QString();
    const bool previouslySelected = previouslyCurrent && previouslyCurrent->isSelected();

    const QSignalBlocker suppressTransientSelection(this);
    const QScopedValueRollback<bool> renderingGuard(renderingSidebar, true);

    BackendChannel* personalChannel = storage.loginUser
        ? storage.getDirectChannelByUserId(storage.loginUser->id) : nullptr;

    // Virtual destinations are a local presentation block, not Mattermost
    // categories. Keep exactly one stable row for each destination directly
    // under the team and ahead of every server-owned category.
    for (int childIndex = teamItem.childCount() - 1; childIndex >= 0; --childIndex) {
        SidebarTreeRow* row = teamItem.child(childIndex);
        if (!row || row->data(0, ItemKindRole).toInt() != VirtualDestinationItemKind) {
            continue;
        }
        if (!VirtualDestinationBlock::contains(
                row->data(0, ItemDestinationRole).toInt())) {
            destroySidebarRow(teamItem.takeChild(childIndex));
        }
    }

    int destinationIndex = 0;
    for (const int destination : VirtualDestinationBlock::Destinations) {
        SidebarTreeRow* row = findVirtualChild(&teamItem, destination);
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
            SidebarTreeRow* candidate = teamItem.child(i);
            if (candidate == row || !candidate
                || candidate->data(0, ItemKindRole).toInt()
                    != VirtualDestinationItemKind
                || candidate->data(0, ItemDestinationRole).toInt()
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

    QMap<QString, SidebarTreeRow*> categories;
    for (int i = 0; i < teamItem.childCount(); ++i) {
        SidebarTreeRow* category = teamItem.child(i);
        if (!category || category->data(0, ItemKindRole).toInt() != CategoryItemKind) {
            continue;
        }
        categories.insert(category->data(0, ItemIdRole).toString(), category);
    }

    // Rows which no longer belong to their current category are reusable. Keep
    // them alive so a server-side move preserves the SidebarTreeRow and ChatArea.
    QMap<QString, QList<SidebarTreeRow*>> movableChannels;
    for (auto it = categories.cbegin(); it != categories.cend(); ++it) {
        QSet<QString> desired;
        const QStringList desiredIds = projection.channelIds.value(it.key());
        for (const QString& id : desiredIds) {
            desired.insert(id);
        }
        SidebarTreeRow* category = it.value();
        for (int row = 0; category && row < category->childCount(); ++row) {
            SidebarTreeRow* child = category->child(row);
            if (!child || child->data(0, ItemKindRole).toInt() != ChannelItemKind) {
                continue;
            }
            const QString channelId = child->data(0, ItemIdRole).toString();
            if (!desired.contains(channelId)) {
                movableChannels[channelId].push_back(child);
            }
        }
    }

    struct ActiveCategory {
        SidebarTreeRow* item = nullptr;
        const SidebarCategory* category = nullptr;
        int desiredRows = 0;
    };
    QVector<ActiveCategory> active;

    const int categoryStart = VirtualDestinationBlock::size();
    int categoryIndex = 0;
    for (const QString& categoryId : projection.categoryOrder) {
        const SidebarCategory* category = state.category(categoryId);

        SidebarTreeRow* categoryItem = categories.value(categoryId, nullptr);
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
        categoryItem->setText(0, categoryDisplayName(*category));
        categoryItem->setData(0, ItemTeamIdRole, teamId);
        // Both controls are paint-only accessories in the existing row.
        // Keep the quick + for Channels/DMs; every server category also gets
        // a menu button in the adjacent slot, without changing row height.
        const bool quickAdd = category->type == QLatin1String("channels")
            || category->type == QLatin1String("direct_messages");
        categoryItem->setData(0, SidebarItem::CategoryActionRole, quickAdd);
        categoryItem->setData(0, SidebarItem::CategoryMenuRole, true);
        categoryItem->setData(0, SidebarItem::MutedRole, category->muted);
        categoryItem->setExpanded(!category->collapsed);

        active.push_back(ActiveCategory {categoryItem, category, 0});
        ++categoryIndex;
    }

    // Place every desired channel row first. Surplus rows are only destroyed
    // after all categories had a chance to claim them.
    for (ActiveCategory& entry : active) {
        SidebarTreeRow* categoryItem = entry.item;
        int rowIndex = 0;
        const auto matches = projection.searchMatches.constFind(entry.category->id);
        for (const QString& channelId : projection.channelIds.value(entry.category->id)) {
            BackendChannel* channel = storage.getChannelById(channelId);
            if (!channel) {
                continue;
            }

            SidebarTreeRow* row = findChannelChild(categoryItem, channelId);
            if (!row) {
                auto& candidates = movableChannels[channelId];
                while (!candidates.isEmpty() && !row) {
                    SidebarTreeRow* candidate = candidates.takeFirst();
                    if (!candidate || !candidate->parent()) {
                        continue;
                    }
                    SidebarTreeRow* oldParent = candidate->parent();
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
            if (row->data(0, SidebarItem::ChannelTypeRole).toInt() != channel->type) {
                updateChannelLabel(*row, *channel, channel->display_name);
            }
            // Only mutate the affected row role when category mute changed;
            // no model reset, no wholesale ChatArea rebuild.
            const bool muted = sidebar.isChannelMuted(channelId);
            if (row->data(0, SidebarItem::MutedRole).toBool() != muted) {
                row->setData(0, ItemMutedRole, muted);
            }
            moveChild(*categoryItem, row, rowIndex++);
            const bool excluded = matches != projection.searchMatches.cend() && !matches->contains(channelId);
            if (row->data(0, SidebarItem::ConversationSearchExcludedRole).toBool() != excluded) {
                row->setData(0, SidebarItem::ConversationSearchExcludedRole, excluded);
                row->setHidden(excluded);
            } else if (excluded) {
                row->setHidden(true);
            }
        }
        entry.desiredRows = rowIndex;
    }

    for (const ActiveCategory& entry : active) {
        while (entry.item->childCount() > entry.desiredRows) {
            SidebarTreeRow* extra = entry.item->takeChild(entry.desiredRows);
            destroySidebarRow(extra);
        }
    }

    // Active categories now occupy the exact range after the fixed local block.
    // Anything trailing that range is stale server state and must not be allowed
    // to consume or reorder the local destinations.
    const int firstStaleIndex = categoryStart + static_cast<int>(active.size());
    while (teamItem.childCount() > firstStaleIndex) {
        SidebarTreeRow* stale = teamItem.takeChild(firstStaleIndex);
        if (!stale) {
            continue;
        }
        if (stale->data(0, ItemKindRole).toInt() == CategoryItemKind) {
            while (stale->childCount() > 0) {
                destroySidebarRow(stale->takeChild(0));
            }
            delete stale;
        } else {
            destroySidebarRow(stale);
        }
    }

    teamItem.setExpanded(true);

    // Reconcile can move (or replace) the current row. Qt sometimes advances
    // the selection to an adjacent item while the old row is detached. Restore
    // by semantic identity, preferring the exact surviving item when a channel
    // is represented in more than one sidebar category. Never navigate here.
    SidebarTreeRow* restored = currentItem();
    if (restored != previouslyCurrent
        || (restored && (restored->data(0, ItemKindRole).toInt() != previousKind
                        || restored->data(0, ItemIdRole).toString() != previousId
                        || restored->data(0, ItemAccountIdRole).toString()
                           != previousAccountId))) {
        restored = nullptr;
    }
    SidebarTreeRow* matchingParent = nullptr;
    SidebarTreeRow* matchingTeam = nullptr;
    SidebarTreeRow* firstMatch = nullptr;
    if (!restored && previouslyCurrent) {
        for (SidebarTreeRow* candidate : allItems()) {
            if (candidate->data(0, ItemKindRole).toInt() != previousKind
                || candidate->data(0, ItemIdRole).toString() != previousId
                || candidate->data(0, ItemAccountIdRole).toString()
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
            if (candidate->data(0, ItemTeamIdRole).toString() == previousTeamId) {
                if (!matchingTeam) {
                    matchingTeam = candidate;
                }
                if (candidate->parent()
                    && candidate->parent()->data(0, ItemIdRole).toString() == previousParentId) {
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
            for (SidebarTreeRow* row : channelToItemMap.value(pageKey)) {
                if (row->data(0, ItemTeamIdRole).toString() == teamId
                    && row->data(0, ItemAccountIdRole).toString() == pageKey.first) {
                    restored = row;
                    break;
                }
            }
            if (!restored) {
                SidebarTreeRow* personal = personalItemForTeam(teamId, pageKey.first);
                if (personal && personal->data(0, ItemChannelIdRole).toString() == channelId
                    && personal->data(0, ItemAccountIdRole).toString() == pageKey.first) {
                    restored = personal;
                }
            }
        }
    }

    const bool select = restored && (previouslySelected || !previouslyCurrent);
    if (restored != currentItem() || (restored && restored->isSelected() != select)) {
        const auto command = select ? QItemSelectionModel::ClearAndSelect
            : (restored ? QItemSelectionModel::Deselect : QItemSelectionModel::Clear);
        setCurrentItem(restored, 0, command);
    }
}

} // namespace Mattermost
