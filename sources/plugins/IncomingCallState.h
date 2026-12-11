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

// Native decline is available in Calls 1.12.5+ and only in DMs.
// Older versions answer with 404; never retry ambiguous transport errors.
inline QString declineIncomingCallPath(const QString& channelId, bool direct)
{
    return direct
        ? QStringLiteral("plugins/com.mattermost.calls/calls/%1/decline").arg(channelId)
        : dismissIncomingCallPath(channelId);
}

// Calls emits a channel-only call_end. It is not evidence that a newer
// invitation/expected join has ended. Require a successful fresh snapshot.
inline bool confirmedCallAbsent(int status, const QJsonObject& response, const QString& expectedId)
{
    if (status < 200 || status >= 300 || expectedId.isEmpty()) return false;
    const auto active = response.value(QStringLiteral("call"));
    if (active.isUndefined() || active.isNull()) return true;
    if (!active.isObject()) return false;
    const auto id = active.toObject().value(QStringLiteral("id")).toString();
    return !id.isEmpty() && id != expectedId;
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
