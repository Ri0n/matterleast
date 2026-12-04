#include "ConversationsManager.h"

#include "backend/Backend.h"
#include "backend/Storage.h"
#include "channel-tree/SidebarChannelMovePolicy.h"

namespace Mattermost {

void ConversationsManager::setCategorySorting(const QString& teamId, const QString& categoryId,
    const QString& sorting, std::function<void(bool)> callback)
{
    const auto* state = teamState(teamId);
    const auto* category = state ? state->category(categoryId) : nullptr;
    if (!backend || !httpConnector || !category || category->teamId != teamId
        || (sorting != QLatin1String("alpha") && sorting != QLatin1String("recent")
            && (sorting != QLatin1String("manual") || !category->supportsManualSort()))) {
        if (callback) callback(false);
        return;
    }
    if (category->sorting == sorting) {
        if (callback) callback(true);
        return;
    }
    auto updated = *category;
    // Persist the semantic order, never a transient frontend filter.
    if (sorting == QLatin1String("manual"))
        updated.channelIds = sidebarManualOrder(updated.channelIds, visibleChannelIds(*category, false));
    updated.sorting = sorting;
    updateCategory(updated, [callback](const SidebarCategory&) { if (callback) callback(true); },
                            [callback] { if (callback) callback(false); });
}

bool ConversationsManager::moveChannelRelative(
    const QString& teamId, const QString& sourceCategoryId,
    const QString& targetCategoryId, const QString& channelId,
    const QString& targetChannelId, bool afterTarget, bool explicitPosition,
    const QString& currentChannelId, std::function<void(bool)> callback)
{
    const auto* state = teamState(teamId);
    if (!backend || !sessionConnections || !httpConnector || !state
        || !storage_.getTeamById(teamId) || !storage_.getChannelById(channelId)
        || (!targetChannelId.isEmpty() && !storage_.getChannelById(targetChannelId)))
        return false;

    const SidebarTeamState before = *state;
    const auto* current = currentChannelId.isEmpty()
        ? nullptr : storage_.getChannelById(currentChannelId);
    const auto next = prepareSidebarChannelMove(
        before, teamId, sourceCategoryId, targetCategoryId, channelId,
        targetChannelId, afterTarget, explicitPosition,
        [this, current](const SidebarCategory& category, bool applySearch) {
            return visibleChannelIds(category, applySearch, current);
        });
    if (!next)
        return false;
    QStringList changed {sourceCategoryId};
    if (sourceCategoryId != targetCategoryId)
        changed.append(targetCategoryId);
    commitSidebarMove(teamId, before, *next, changed, std::move(callback));
    return true;
}

bool ConversationsManager::moveCategoryRelative(
    const QString& teamId, const QString& categoryId,
    const QString& targetCategoryId, bool afterTarget, std::function<void(bool)> callback)
{
    const auto* state = teamState(teamId);
    if (!backend || !sessionConnections || !httpConnector || !state
        || !storage_.getTeamById(teamId)
        || !state->category(categoryId) || !state->category(targetCategoryId)
        || state->category(categoryId)->teamId != teamId
        || state->category(targetCategoryId)->teamId != teamId)
        return false;
    const SidebarTeamState before = *state;
    SidebarTeamState next = before;
    if (!reorderSidebarCategory(next.order, categoryId, targetCategoryId, afterTarget))
        return false;
    commitSidebarMove(teamId, before, next, {}, std::move(callback));
    return true;
}

void ConversationsManager::commitSidebarMove(
    const QString& teamId, const SidebarTeamState& before,
    const SidebarTeamState& optimistic, const QStringList& changedCategories,
    std::function<void(bool)> callback)
{
    // The account service, not a particular sidebar/view, owns the pending
    // mutation. Its callbacks must not affect a replacement transport or a
    // newer move on the same team.
    const QPointer<ConversationsManager> guard(this);
    const QPointer<QObject> session(sessionConnections);
    const quint64 mutation = ++sidebarMutationGeneration[teamId];
    const quint64 catalog = catalogSnapshotGeneration;
    const auto current = [guard, session, teamId, mutation, catalog] {
        return guard && session && guard->sessionConnections.data() == session.data()
            && guard->catalogSnapshotGeneration == catalog
            && guard->sidebarMutationGeneration.value(teamId) == mutation
            && guard->storage_.getTeamById(teamId) && guard->teamState(teamId);
    };
    const auto verify = [guard, current, teamId] {
        if (!current())
            return;
        guard->retrieveCategories(*guard->storage_.getTeamById(teamId),
            [guard, current, teamId](const SidebarTeamState& serverState) {
                if (current())
                    guard->applyLocalTeamState(teamId, serverState);
            }, {}, false);
    };
    const auto accepted = [current, verify, callback] {
        const bool active = current();
        if (active)
            verify();
        if (callback)
            callback(active);
    };
    const auto rollback = [guard, current, teamId, before, verify, callback] {
        if (current()) {
            guard->applyLocalTeamState(teamId, before);
            // Roll back immediately; the subsequent GET is authoritative.
            verify();
        }
        if (callback)
            callback(false);
    };

    applyLocalTeamState(teamId, optimistic);
    if (!current()) {
        if (callback)
            callback(false);
        return;
    }

    if (changedCategories.isEmpty()) {
        updateCategoryOrder(teamId, optimistic.order, accepted, rollback, false);
    } else if (changedCategories.size() == 1) {
        updateCategory(*optimistic.category(changedCategories.first()),
            [accepted](const SidebarCategory&) { accepted(); }, rollback, false);
    } else {
        QVector<SidebarCategory> payload;
        for (const QString& id : changedCategories)
            payload.append(*optimistic.category(id));
        updateCategories(teamId, payload,
            [accepted](const SidebarTeamState&) { accepted(); }, rollback, false);
    }
}

} // namespace Mattermost
