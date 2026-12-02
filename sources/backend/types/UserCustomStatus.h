#pragma once

#include <QDateTime>
#include "BackendUser.h"

namespace Mattermost::UserCustomStatus {

// The custom status is already part of the ordinary Mattermost user profile.
// Keep it separate from the display name (used for search, sort and mentions).
inline bool isExpired(const BackendUser& user)
{
    const QString& until = user.props.customStatus.expiresAt;
    // Mattermost stores ExpiresAt as Go time.Time. A custom status that does
    // not expire can serialize the zero value as 0001-01-01T00:00:00Z.
    // Treat this sentinel as "no deadline", not as an expired status.
    if (until.isEmpty() || until.startsWith(QStringLiteral("0001-01-01"))) {
        return false;
    }
    const QDateTime deadline = QDateTime::fromString(until, Qt::ISODate);
    return deadline.isValid() && deadline <= QDateTime::currentDateTime();
}

inline QString name(const BackendUser& user)
{
    if (isExpired(user)) {
        return {};
    }
    QString value = user.props.customStatus.emoji.trimmed();
    if (value.size() >= 2 && value.startsWith(QLatin1Char(':'))
        && value.endsWith(QLatin1Char(':'))) {
        value = value.mid(1, value.size() - 2);
    }
    return value;
}

inline QString text(const BackendUser& user)
{
    return isExpired(user) ? QString() : user.props.customStatus.text;
}

} // namespace Mattermost::UserCustomStatus
