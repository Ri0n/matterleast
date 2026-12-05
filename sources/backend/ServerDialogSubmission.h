#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QStringList>
#include <QVariant>

namespace Mattermost {

inline QString serverDialogDefaultText(const QJsonValue& value)
{
    return value.isString() || value.isDouble() || value.isBool()
        ? value.toVariant().toString() : QString();
}

inline bool serverDialogDefaultBool(const QJsonValue& value)
{
    const auto text = serverDialogDefaultText(value).trimmed().toLower();
    return text == QLatin1String("true") || text == QLatin1String("1") || text == QLatin1String("yes");
}

// Index into the actual option array, not the presentation's optional
// placeholder. Radio without a valid explicit default must remain unset.
inline int serverDialogInitialChoice(const QJsonObject& field)
{
    const auto options = field.value("options").toArray();
    const auto initial = serverDialogDefaultText(field.value("default"));
    if (!initial.isEmpty()) {
        for (int i = 0; i < options.size(); ++i)
            if (options.at(i).toObject().value("value").toVariant().toString() == initial)
                return i;
    }
    return field.value("type").toString() == QLatin1String("radio")
        || field.value("optional").toBool() || options.isEmpty() ? -1 : 0;
}

inline QStringList serverDialogMultiDefaults(const QJsonObject& field)
{
    const auto defaults = serverDialogDefaultText(field.value("default")).split(QLatin1Char(','), Qt::SkipEmptyParts);
    QStringList result;
    for (const auto& option : field.value("options").toArray()) {
        const auto value = option.toObject().value("value").toVariant().toString();
        if (defaults.contains(value) && !result.contains(value))
            result.append(value);
    }
    return result;
}

inline QJsonValue serverDialogTextValue(const QString& text, const QString& subtype)
{
    if (subtype == QLatin1String("number")) {
        bool ok = false;
        const double number = text.toDouble(&ok);
        if (ok)
            return QJsonValue(number);
    }
    return QJsonValue(text);
}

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
