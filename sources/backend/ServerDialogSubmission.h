#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>

namespace Mattermost {

inline bool serverDialogValueMissing(const QJsonValue& value)
{
    return value.isUndefined() || value.isNull()
        || (value.isString() && value.toString().isEmpty())
        || (value.isArray() && value.toArray().isEmpty());
}

inline QString serverDialogFieldError(const QJsonValue& value, const QString& displayName,
                                      bool optional, int minLength, int maxLength)
{
    if (!optional && serverDialogValueMissing(value))
        return QObject::tr("%1 is required.").arg(displayName);
    if (value.isString()) {
        const int length = value.toString().size();
        if (minLength > 0 && length < minLength)
            return QObject::tr("%1 must contain at least %2 characters.").arg(displayName).arg(minLength);
        if (maxLength > 0 && length > maxLength)
            return QObject::tr("%1 must contain at most %2 characters.").arg(displayName).arg(maxLength);
    }
    return {};
}

inline QJsonObject serverDialogRequest(const QJsonObject& dialog, const QString& url,
    const QString& channel, const QString& team, const QJsonObject& submission, bool cancelled)
{
    QJsonObject request {
        {QStringLiteral("callback_id"), dialog.value(QStringLiteral("callback_id")).toString()},
        {QStringLiteral("channel_id"), channel},
        {QStringLiteral("state"), dialog.value(QStringLiteral("state")).toString()},
        {QStringLiteral("submission"), submission},
        {QStringLiteral("team_id"), team},
        {QStringLiteral("url"), url},
    };
    if (cancelled)
        request.insert(QStringLiteral("cancelled"), true);
    return request;
}

} // namespace Mattermost
