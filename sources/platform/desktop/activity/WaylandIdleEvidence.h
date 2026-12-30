// SPDX-License-Identifier: MIT
#pragma once

#include <QtGlobal>

namespace Mattermost {

// The compositor reports threshold crossings, not an exact last-input time.
// Don't assume activity just because a newly created watch starts non-idle.
class WaylandIdleEvidence
{
public:
    static constexpr int WatchTimeoutMs = 1000;
    static constexpr int InitialObservationMs = 2 * WatchTimeoutMs;

    void arm(qint64 now) { *this = {}; _armedAt = now; }
    void confirm(qint64 now)
    {
        // The timer begins on the server, not when the request is queued.
        if (!_confirmed) {
            _confirmed = true;
            _armedAt = now;
        }
    }

    void idled(qint64 now)
    {
        _idleSince = now;
        // An initial idled event cannot distinguish a long-idle user from
        // someone who stopped typing just before the watch was installed.
    }

    // Also true when the seat was idle at startup and its duration is unknown.
    bool isIdle() const { return _idleSince >= 0; }

    void resumed()
    {
        _activeObserved = true;
        _idleSince = -1;
    }

    qint64 idleMs(qint64 now)
    {
        if (!_confirmed || _armedAt < 0 || now < _armedAt)
            return -1;
        if (isIdle())
            return _activeObserved && now >= _idleSince
                ? WatchTimeoutMs + now - _idleSince : -1;
        if (!_activeObserved && now - _armedAt < InitialObservationMs)
            return -1;
        _activeObserved = true;
        return 0; // Known to be below the short notification threshold.
    }

private:
    qint64 _armedAt = -1;
    qint64 _idleSince = -1;
    bool _confirmed = false;
    bool _activeObserved = false;
};

} // namespace Mattermost
