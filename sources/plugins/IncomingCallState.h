// SPDX-License-Identifier: MIT
#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QVariant>

namespace Mattermost {
inline constexpr qint64 IncomingCallFreshnessMs = 60000;

inline QString dismissIncomingCallPath(const QString& channelId)
{
    return QStringLiteral("plugins/com.mattermost.calls/calls/%1/dismiss-notification").arg(channelId);
}

inline bool recentIncomingCallStart(qint64 startAt)
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    return startAt >= now - IncomingCallFreshnessMs && startAt <= now + IncomingCallFreshnessMs;
}

// Shared by live push reconciliation and the read-only cold verifier. The
// enclosing request must already be authenticated as user and scoped to
// the expected channel. A push itself grants no authority.
inline bool verifiedIncomingCallState(const QJsonObject& active, const QString& user,
                                      const QString& post)
{
    const auto owner = active.value(QStringLiteral("owner_id")).toString();
    if (user.isEmpty() || post.isEmpty() || owner.isEmpty() || owner == user
        || active.value(QStringLiteral("id")).toString().isEmpty()
        || active.value(QStringLiteral("post_id")).toString() != post
        || !recentIncomingCallStart(active.value(QStringLiteral("start_at")).toVariant().toLongLong())
        || active.value(QStringLiteral("dismissed_notification")).toObject().value(user).toBool())
        return false;
    const auto sessions = active.value(QStringLiteral("sessions"));
    if (!sessions.isArray()) return false;
    for (const auto& session : sessions.toArray())
        if (session.toObject().value(QStringLiteral("user_id")).toString() == user)
            return false;
    return true;
}
} // namespace Mattermost
