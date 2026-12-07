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
    bool supportsMute() const { return type != QLatin1String("direct_messages"); }
    bool supportsManualSort() const { return type != QLatin1String("direct_messages"); }
    QString effectiveSorting() const
    {
        return sorting.isEmpty() ? (supportsManualSort() ? QStringLiteral("alpha") : QStringLiteral("recent"))
                                 : sorting;
    }
};

struct SidebarTeamState {
    QMap<QString, SidebarCategory> categories;
    QStringList order;

    SidebarCategory* category(const QString& categoryId);
    const SidebarCategory* category(const QString& categoryId) const;
    SidebarCategory* categoryByType(const QString& type);
    const SidebarCategory* categoryByType(const QString& type) const;
    const SidebarCategory* categoryForChannel(const QString& channelId) const;
};

} // namespace Mattermost
