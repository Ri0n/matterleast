#pragma once

#include <QString>
#include <QStringList>
#include <optional>

#include "SidebarManualOrder.h"
#include "SidebarTeamProjection.h"

namespace Mattermost {

// Built-in Favorites is a valid server-side destination, unlike the
// automatic Channels and Direct Messages categories. A category must never
// list itself as a destination in its own "Move to category" submenu.
inline bool sidebarCategoryIsMoveTarget(const QString& type,
                                       const QString& categoryId,
                                       const QString& sourceCategoryId)
{
    return !categoryId.isEmpty() && categoryId != sourceCategoryId
        && (type == QLatin1String("custom")
            || type == QLatin1String("favorites"));
}

inline bool reorderSidebarChannel(QStringList& channelIds,
                                  const QString& channelId,
                                  const QString& targetChannelId,
                                  bool afterTarget)
{
    const QStringList before = channelIds;
    const int oldIndex = channelIds.indexOf(channelId);
    if (oldIndex < 0) {
        return false;
    }

    channelIds.removeAt(oldIndex);
    int insertIndex = channelIds.size();
    if (!targetChannelId.isEmpty()) {
        const int targetIndex = channelIds.indexOf(targetChannelId);
        if (targetIndex >= 0) {
            insertIndex = targetIndex + (afterTarget ? 1 : 0);
        }
    }
    channelIds.insert(insertIndex, channelId);
    return channelIds != before;
}

inline bool reorderSidebarCategory(QStringList& categoryIds,
                                   const QString& categoryId,
                                   const QString& targetCategoryId,
                                   bool afterTarget)
{
    const QStringList before = categoryIds;
    const int oldIndex = categoryIds.indexOf(categoryId);
    if (oldIndex < 0 || targetCategoryId.isEmpty() || categoryId == targetCategoryId) {
        return false;
    }

    categoryIds.removeAt(oldIndex);
    const int targetIndex = categoryIds.indexOf(targetCategoryId);
    if (targetIndex < 0) {
        categoryIds = before;
        return false;
    }

    categoryIds.insert(targetIndex + (afterTarget ? 1 : 0), categoryId);
    return categoryIds != before;
}

inline bool moveSidebarChannel(QStringList& sourceChannelIds,
                               QStringList& targetChannelIds,
                               const QString& channelId,
                               const QString& targetChannelId = {},
                               bool afterTarget = false)
{
    if (channelId.isEmpty()) {
        return false;
    }

    const QStringList sourceBefore = sourceChannelIds;
    const QStringList targetBefore = targetChannelIds;
    sourceChannelIds.removeAll(channelId);
    targetChannelIds.removeAll(channelId);

    int insertIndex = targetChannelIds.size();
    if (!targetChannelId.isEmpty()) {
        const int targetIndex = targetChannelIds.indexOf(targetChannelId);
        if (targetIndex >= 0) {
            insertIndex = targetIndex + (afterTarget ? 1 : 0);
        }
    }
    targetChannelIds.insert(insertIndex, channelId);
    return sourceChannelIds != sourceBefore || targetChannelIds != targetBefore;
}

// Resolve a semantic drop against the latest canonical team state, not the
// potentially stale rows retained during a drag. Return only the optimistic
// category state; network persistence and rollback remain the caller's job.
inline std::optional<SidebarTeamState> prepareSidebarChannelMove(
    const SidebarTeamState& before, const QString& teamId,
    const QString& sourceCategoryId, const QString& targetCategoryId,
    const QString& channelId, const QString& targetChannelId,
    bool afterTarget, bool explicitPosition, const SidebarVisibleChannels& visibleChannels)
{
    const auto* source = before.category(sourceCategoryId);
    const auto* target = before.category(targetCategoryId);
    if (!source || !target || teamId.isEmpty() || source->teamId != teamId
        || target->teamId != teamId || channelId.isEmpty()
        || !source->channelIds.contains(channelId)
        || (!targetChannelId.isEmpty() && (targetChannelId == channelId
            || !target->channelIds.contains(targetChannelId))))
        return std::nullopt;

    SidebarTeamState next = before;
    auto* sourceUpdate = next.category(sourceCategoryId);
    auto* targetUpdate = next.category(targetCategoryId);
    if (sourceCategoryId == targetCategoryId) {
        if (channelId == targetChannelId)
            return std::nullopt;
        if (sourceUpdate->sorting != QLatin1String("manual"))
            sourceUpdate->channelIds = sidebarManualOrder(
                sourceUpdate->channelIds, visibleChannels(*source, true));
        if (!reorderSidebarChannel(sourceUpdate->channelIds, channelId,
                                   targetChannelId, afterTarget))
            return std::nullopt;
        sourceUpdate->sorting = QStringLiteral("manual");
    } else {
        if (explicitPosition && targetUpdate->sorting != QLatin1String("manual"))
            targetUpdate->channelIds = sidebarManualOrder(
                targetUpdate->channelIds, visibleChannels(*target, true));
        if (!moveSidebarChannel(sourceUpdate->channelIds, targetUpdate->channelIds,
                                channelId, targetChannelId, afterTarget))
            return std::nullopt;
        if (explicitPosition)
            targetUpdate->sorting = QStringLiteral("manual");
    }
    return next;
}

} // namespace Mattermost
