#include "SidebarTeamState.h"

#include <QJsonArray>
#include <QVariant>

namespace Mattermost {

SidebarCategory SidebarCategory::fromJson(const QJsonObject& object)
{
    SidebarCategory category;
    category.id = object.value(QStringLiteral("id")).toString();
    category.userId = object.value(QStringLiteral("user_id")).toString();
    category.teamId = object.value(QStringLiteral("team_id")).toString();
    category.sortOrder = object.value(QStringLiteral("sort_order")).toVariant().toLongLong();
    category.sorting = object.value(QStringLiteral("sorting")).toString();
    category.type = object.value(QStringLiteral("type")).toString();
    category.displayName = object.value(QStringLiteral("display_name")).toString();
    category.muted = object.value(QStringLiteral("muted")).toBool();
    category.collapsed = object.value(QStringLiteral("collapsed")).toBool();

    for (const auto& channelId : object.value(QStringLiteral("channel_ids")).toArray()) {
        category.channelIds.push_back(channelId.toString());
    }

    return category;
}

QJsonObject SidebarCategory::toJson() const
{
    QJsonArray channels;
    for (const auto& channelId : channelIds) {
        channels.push_back(channelId);
    }

    return QJsonObject {
        {QStringLiteral("id"), id},
        {QStringLiteral("user_id"), userId},
        {QStringLiteral("team_id"), teamId},
        {QStringLiteral("sort_order"), static_cast<double>(sortOrder)},
        {QStringLiteral("sorting"), sorting},
        {QStringLiteral("type"), type},
        {QStringLiteral("display_name"), displayName},
        {QStringLiteral("muted"), muted},
        {QStringLiteral("collapsed"), collapsed},
        {QStringLiteral("channel_ids"), channels},
    };
}

SidebarCategory* SidebarTeamState::category(const QString& categoryId)
{
    auto it = categories.find(categoryId);
    return it == categories.end() ? nullptr : &it.value();
}

const SidebarCategory* SidebarTeamState::category(const QString& categoryId) const
{
    auto it = categories.constFind(categoryId);
    return it == categories.cend() ? nullptr : &it.value();
}

SidebarCategory* SidebarTeamState::categoryByType(const QString& type)
{
    for (auto it = categories.begin(); it != categories.end(); ++it) {
        if (it->type == type) {
            return &it.value();
        }
    }
    return nullptr;
}

const SidebarCategory* SidebarTeamState::categoryByType(const QString& type) const
{
    for (auto it = categories.cbegin(); it != categories.cend(); ++it) {
        if (it->type == type) {
            return &it.value();
        }
    }
    return nullptr;
}

const SidebarCategory* SidebarTeamState::categoryForChannel(const QString& channelId) const
{
    for (const auto& id : order) {
        const auto* candidate = category(id);
        if (candidate && candidate->channelIds.contains(channelId))
            return candidate;
    }
    return nullptr;
}

} // namespace Mattermost
