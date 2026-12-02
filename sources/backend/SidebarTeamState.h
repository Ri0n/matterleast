#pragma once

#include <QJsonObject>
#include <QMap>
#include <QStringList>

namespace Mattermost {

struct SidebarCategory {
    QString id;
    QString userId;
    QString teamId;
    qint64 sortOrder = 0;
    QString sorting;
    QString type;
    QString displayName;
    bool muted = false;
    bool collapsed = false;
    QStringList channelIds;

    static SidebarCategory fromJson(const QJsonObject& object);
    QJsonObject toJson() const;

    bool isCustom() const { return type == QStringLiteral("custom"); }
};

struct SidebarTeamState {
    QMap<QString, SidebarCategory> categories;
    QStringList order;

    SidebarCategory* category(const QString& categoryId);
    const SidebarCategory* category(const QString& categoryId) const;
    SidebarCategory* categoryByType(const QString& type);
    const SidebarCategory* categoryByType(const QString& type) const;
};

} // namespace Mattermost
