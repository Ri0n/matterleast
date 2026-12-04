// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonObject>
#include <QString>

namespace Mattermost {

struct PostPriority
{
    QString value;
    bool requestedAck = false;
    bool persistentNotifications = false;

    static bool valid(const QString& value)
    {
        return value.isEmpty() || value == QLatin1String("important")
            || value == QLatin1String("urgent");
    }

    QJsonObject metadata() const
    {
        if (value.isEmpty() || !valid(value))
            return {};
        QJsonObject priority{{QStringLiteral("priority"), value},
                             {QStringLiteral("requested_ack"), requestedAck}};
        if (value == QLatin1String("urgent"))
            priority.insert(QStringLiteral("persistent_notifications"), persistentNotifications);
        return {{QStringLiteral("priority"), priority}};
    }
};

} // namespace Mattermost
