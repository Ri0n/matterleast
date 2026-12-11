// SPDX-License-Identifier: MIT
#pragma once

#include <QDateTime>
#include <QString>
#include <QTimeZone>

namespace Mattermost::PostTimeChoice {

// Calendar presets use local civil time (not a fixed 24-hour duration).
inline QDateTime resolve(const QString& choice, const QDateTime& now = QDateTime::currentDateTime())
{
    if (choice == QLatin1String("30m")) return now.addSecs(30 * 60);
    if (choice == QLatin1String("1h")) return now.addSecs(60 * 60);
    if (choice == QLatin1String("2h")) return now.addSecs(2 * 60 * 60);
    if (choice == QLatin1String("tomorrow"))
        return QDateTime(now.date().addDays(1), QTime(9, 0), now.timeZone());
    if (choice == QLatin1String("monday"))
        return QDateTime(now.date().addDays(8 - now.date().dayOfWeek()), QTime(9, 0), now.timeZone());
    // Custom input uses an unambiguous ISO local date and time. Reject
    // normalized/nonexistent wall times rather than silently changing them.
    const auto date = QDate::fromString(choice.left(10), Qt::ISODate);
    const auto time = QTime::fromString(choice.mid(11), QStringLiteral("HH:mm"));
    if (choice.size() != 16 || choice.at(10) != QLatin1Char('T') || !date.isValid() || !time.isValid())
        return {};
    const QDateTime value(date, time, now.timeZone());
    return value.date() == date && value.time() == time ? value : QDateTime{};
}

} // namespace Mattermost::PostTimeChoice
