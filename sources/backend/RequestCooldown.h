// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QCache>
#include <QDeadlineTimer>
#include <QString>

namespace Mattermost {

// Bound memory even if a long scroll encounters many inaccessible records.
// Expiry permits new demand without scheduling any background traffic.
class RequestCooldown
{
public:
    bool active(const QString& key) const
    {
        const auto* deadline = failures_.object(key);
        return deadline && !deadline->hasExpired();
    }
    void record(const QString& key, int milliseconds = 15000)
    {
        failures_.insert(key, new QDeadlineTimer(milliseconds, Qt::PreciseTimer));
    }
    void remove(const QString& key) { failures_.remove(key); }
    void clear() { failures_.clear(); }

private:
    QCache<QString, QDeadlineTimer> failures_{1024};
};

} // namespace Mattermost
