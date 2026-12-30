// SPDX-License-Identifier: MIT
#include "ChannelProjection.h"
#include "SidebarItem.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/ConversationsManager.h"
#include "backend/SidebarConversationSearchPolicy.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {

QMap<QString, Account*> ChannelProjection::sync(bool enabled, const QString& directLabel)
{
    QStringList desired;
    QHash<QString, QString> labels;
    QMap<QString, Account*> accounts;
    if (enabled) {
        for (const auto& view : manager.layout().views) {
            if (view.id != manager.activeViewId())
                continue;
            for (const auto& id : view.accountIds) {
                auto* owner = manager.account(id);
                const auto* record = manager.layout().account(id);
                if (!owner || !record)
                    continue;
                desired.append(id);
                labels.insert(id, record->name);
                accounts.insert(id, owner);
            }
            break;
        }
    }
    for (const auto& id : sources.ids()) {
        if (accounts.value(id) != sources.account(id) || !accounts.contains(id)) {
            if (auto* owner = sources.account(id))
                owner->conversations().setConversationSearchTerm({});
            sources.detach(id, false);
        }
    }
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        sources.watchAccount(*it.value());
        it.value()->conversations().setConversationSearchTerm(filter);
    }
    if (desired != ids) {
        const auto previous = model.teamRows().keys();
        for (const auto& key : previous) {
            if (desired.contains(key.first))
                continue;
            // The node detaches itself, including when its parent is the invisible root.
            delete model.teamRows().value(key);
        }
        ids = desired;
        const auto roots = reconcileSidebarAccountRoots(model, desired, labels, directLabel);
        shared = roots.sharedConversations;
    } else {
        updateSidebarAccountLabels(model, labels);
    }
    return accounts;
}

void ChannelProjection::merged(BackendChannel* current)
{
    bool alphabetical = false;
    for (const auto& view : manager.layout().views) {
        if (view.id == manager.activeViewId()) {
            alphabetical = view.directMessagesSorting == QLatin1String("alpha");
            break;
        }
    }
    sources.reconcileMerged(*shared, ids, alphabetical, current);
}

void ChannelProjection::reconcile(BackendChannel* current, const QHash<int, QString>& destinations)
{
    const auto previous = model.teamRows().keys();
    for (const auto& key : previous) {
        auto* owner = sources.account(key.first);
        const auto* team = owner ? owner->storage()->getTeamById(key.second) : nullptr;
        if (team && !team->delete_at)
            continue;
        delete model.teamRows().value(key);
    }
    const SidebarTeamState emptyState;
    const bool merged = ids.size() > 1;
    for (const auto& id : ids) {
        auto* owner = sources.account(id);
        if (!owner)
            continue;
        auto& storage = *owner->storage();
        for (auto& entry : storage.teams) {
            auto& team = entry.second;
            if (team.delete_at)
                continue;
            auto* row = ensureSidebarTeam(model, id, team.id, team.display_name).first;
            if (!row)
                continue;
            sources.observeTeam(id, team);
            const auto* state = owner->conversations().teamState(team.id);
            sources.reconcileTeam(id, *row, state ? *state : emptyState, merged, current,
                destinations, &manager);
        }
    }
    for (auto* team : model.teamRows())
        team->setData(SidebarItem::CategoryCollapsedRole,
            SidebarChannelSources::branchCollapsed(&manager, *team));
    for (const auto& id : ids)
        if (auto* root = sidebarAccountRoot(model, id))
            root->setData(SidebarItem::CategoryCollapsedRole,
                SidebarChannelSources::branchCollapsed(&manager, *root));
    if (shared) {
        shared->setData(SidebarItem::CategoryCollapsedRole,
            SidebarChannelSources::branchCollapsed(&manager, *shared));
        this->merged(current);
    }

    // The shared directory projection admits old DM/GM matches beyond the
    // normal sidebar limit. Like Widgets, also filter every visible occurrence
    // (ordinary channels, favorites, custom categories and local destinations).
    // Keep team/account roots addressable for Quick's selected-team rootIndex.
    const bool searching = !filter.isEmpty();
    const auto filterRows = [&](auto&& self, SidebarTreeNode& row) -> bool {
        const auto kind = row.data(SidebarItem::KindRole).toInt();
        bool matches = !searching;
        if (kind == SidebarItem::Channel) {
            if (searching) {
                const auto* owner = sources.account(row.data(SidebarItem::AccountIdRole).toString());
                const auto* channel = owner
                    ? owner->storage()->getChannelById(row.data(SidebarItem::IdRole).toString()) : nullptr;
                const auto* user = channel && channel->type == BackendChannel::directChannel
                    ? owner->storage()->getUserById(channel->name) : nullptr;
                matches = matchesConversationSearch(filter, row.text(),
                    channel ? channel->localDisplayName(false) : QString(),
                    user ? user->username : QString(), user ? user->email : QString());
            }
        } else if (kind == SidebarItem::VirtualDestination) {
            matches = !searching || row.text().contains(filter, Qt::CaseInsensitive);
        } else {
            for (int i = 0; i < row.childCount(); ++i)
                matches = self(self, *row.childNode(i)) || matches;
            if (kind == SidebarItem::Team || kind == SidebarItem::AccountRoot)
                matches = true;
        }
        row.setData(SidebarItem::ConversationSearchExcludedRole, !matches);
        return matches;
    };
    for (int i = 0; i < model.rootNode()->childCount(); ++i)
        filterRows(filterRows, *model.rootNode()->childNode(i));
}

} // namespace Mattermost
