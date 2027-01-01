#pragma once

#include <algorithm>
#include <limits>

#include <QHash>
#include <QStringList>

namespace Mattermost {

// One IndexedPostSource owns one channel or thread and one expiry timer.
class TypingActivityState
{
public:
    bool observe(const QString& userId, qint64 nowMs, qint64 lifetimeMs)
    {
        if (userId.isEmpty())
            return false;
        const auto previousSize = _users.size();
        _users.insert(userId, nowMs + std::max<qint64>(1000, lifetimeMs));
        return _users.size() != previousSize;
    }

    bool remove(const QString& userId) { return _users.remove(userId) != 0; }
    bool contains(const QString& userId) const { return _users.contains(userId); }

    QStringList users() const
    {
        QStringList result = _users.keys();
        result.sort();
        return result;
    }

    bool expire(qint64 nowMs)
    {
        const auto previousSize = _users.size();
        for (auto it = _users.begin(); it != _users.end();) {
            if (it.value() <= nowMs)
                it = _users.erase(it);
            else
                ++it;
        }
        return _users.size() != previousSize;
    }

    qint64 nextExpiryMs() const
    {
        qint64 result = std::numeric_limits<qint64>::max();
        for (const auto expiry : _users)
            result = std::min(result, expiry);
        return result;
    }

    bool clear()
    {
        if (_users.isEmpty())
            return false;
        _users.clear();
        return true;
    }

private:
    QHash<QString, qint64> _users;
};

} // namespace Mattermost
