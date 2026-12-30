// SPDX-License-Identifier: MIT
#include "WaylandIdleSource.h"

#ifdef Q_OS_LINUX

#include "WaylandIdleEvidence.h"
#include <QElapsedTimer>
#include <QDebug>
#include <memory>
#include <limits>
#include <algorithm>

#ifdef MATTERLEAST_HAVE_WAYLAND_IDLE
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <wayland-client.h>
#include "ext-idle-notify-v1-client.h"
#endif

#ifdef MATTERLEAST_HAVE_MUTTER_IDLE
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <optional>
#endif

namespace Mattermost {
namespace {

#ifdef MATTERLEAST_HAVE_WAYLAND_IDLE
// Use an independent connection, not Qt's private Wayland API or its event
// queue. All dispatch is nonblocking on the existing one-second sample timer.
class WaylandIdleSource
{
public:
    ~WaylandIdleSource() { reset(); }

    qint64 sample(qint64 now)
    {
        _now = now;
        if (!_display) {
            if (now < _retryAt)
                return -1;
            _display = wl_display_connect(nullptr);
            if (!_display) {
                _retryAt = now + RetryMs;
                return -1;
            }
            _connectedAt = now;
            _registry = wl_display_get_registry(_display);
            if (!_registry) {
                reset();
                return -1;
            }
            static const wl_registry_listener listener {global, removed};
            wl_registry_add_listener(_registry, &listener, this);
        }

        // Check the gap before dispatching queued acknowledgements after sleep.
        if (now - (_lastSync >= 0 ? _lastSync : _connectedAt) > 5000
            || !pump() || _invalid) {
            reset();
            return -1;
        }
        // A sync is also a liveness fence: a hung or disconnected compositor
        // must not leave the last "active" state valid indefinitely.
        if (!_sync) {
            if (!verifyIdle()) {
                reset();
                return -1;
            }
            _sync = wl_display_sync(_display);
            if (!_sync) {
                reset();
                return -1;
            }
            _syncObservesWatch = _notification != nullptr;
            static const wl_callback_listener listener {synced};
            wl_callback_add_listener(_sync, &listener, this);
        }
        if (wl_display_flush(_display) < 0 && errno != EAGAIN) {
            reset();
            return -1;
        }
        if (_lastSync < 0 || now - _lastSync > 3000)
            return -1;
        return _evidence.idleMs(now);
    }

private:
    static constexpr int RetryMs = 30000;

    bool pump()
    {
        while (wl_display_prepare_read(_display) != 0) {
            if (wl_display_dispatch_pending(_display) < 0)
                return false;
        }
        if (wl_display_flush(_display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(_display);
            return false;
        }
        pollfd fd {wl_display_get_fd(_display), POLLIN, 0};
        const int ready = poll(&fd, 1, 0);
        if (ready < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            wl_display_cancel_read(_display);
            return ready < 0 && errno == EINTR;
        }
        if (ready > 0 && (fd.revents & POLLIN)) {
            if (wl_display_read_events(_display) < 0)
                return false;
        } else {
            wl_display_cancel_read(_display);
        }
        return wl_display_dispatch_pending(_display) >= 0;
    }

    void reset()
    {
        // The connection is dedicated to this source. Destroy local proxies
        // without sending requests to a possibly broken compositor.
        if (_sync) wl_proxy_destroy(reinterpret_cast<wl_proxy*>(_sync));
        if (_probe) wl_proxy_destroy(reinterpret_cast<wl_proxy*>(_probe));
        if (_notification) wl_proxy_destroy(reinterpret_cast<wl_proxy*>(_notification));
        if (_notifier) wl_proxy_destroy(reinterpret_cast<wl_proxy*>(_notifier));
        if (_seat) wl_proxy_destroy(reinterpret_cast<wl_proxy*>(_seat));
        if (_registry) wl_proxy_destroy(reinterpret_cast<wl_proxy*>(_registry));
        if (_display) wl_display_disconnect(_display);
        _display = nullptr;
        _registry = nullptr;
        _seat = nullptr;
        _notifier = nullptr;
        _notification = nullptr;
        _probe = nullptr;
        _probeSince = -1;
        _sync = nullptr;
        _seatName = _notifierName = 0;
        _lastSync = -1;
        _syncObservesWatch = false;
        _invalid = false;
        _evidence = {};
        _retryAt = _now + RetryMs;
    }

    // KWin can keep a v1 watch idle across both an inhibitor and user input.
    // Leave it subscribed to resumed while a second watch checks continuity.
    bool verifyIdle()
    {
        if (!_notification || ext_idle_notifier_v1_get_version(_notifier) >=
                EXT_IDLE_NOTIFIER_V1_GET_INPUT_IDLE_NOTIFICATION_SINCE_VERSION)
            return true;

        if (!_probe) {
            if (!_evidence.isIdle())
                return true;
            _probe = ext_idle_notifier_v1_get_idle_notification(
                _notifier, WaylandIdleEvidence::WatchTimeoutMs, _seat);
            if (!_probe)
                return false;
            _probeSince = -1;
            listen(_probe);
        } else if (!_evidence.isIdle()) {
            ext_idle_notification_v1_destroy(_probe);
            _probe = nullptr;
        } else if (_probeSince >= 0 && _now - _probeSince >= WaylandIdleEvidence::InitialObservationMs) {
            // The new, acknowledged watch stayed active. Keep it for the
            // transition back to idle when playback ends.
            ext_idle_notification_v1_destroy(_notification);
            _notification = _probe;
            _probe = nullptr;
            _evidence.resumed();
        }
        return true;
    }

    void listen(ext_idle_notification_v1* watch)
    {
        static const ext_idle_notification_v1_listener listener {idled, resumed};
        ext_idle_notification_v1_add_listener(watch, &listener, this);
    }

    void arm()
    {
        if (_notification || !_seat || !_notifier)
            return;
        if (ext_idle_notifier_v1_get_version(_notifier) >=
                EXT_IDLE_NOTIFIER_V1_GET_INPUT_IDLE_NOTIFICATION_SINCE_VERSION) {
            _notification = ext_idle_notifier_v1_get_input_idle_notification(
                _notifier, WaylandIdleEvidence::WatchTimeoutMs, _seat);
        } else {
            _notification = ext_idle_notifier_v1_get_idle_notification(
                _notifier, WaylandIdleEvidence::WatchTimeoutMs, _seat);
        }
        if (!_notification) {
            _invalid = true;
            return;
        }
        _evidence.arm(_now);
        listen(_notification);
    }

    static void global(void* data, wl_registry* registry, uint32_t name,
                       const char* interface, uint32_t version)
    {
        auto& self = *static_cast<WaylandIdleSource*>(data);
        if (!self._seat && std::strcmp(interface, wl_seat_interface.name) == 0) {
            self._seat = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
            self._seatName = name;
            // We never obtain input devices or inspect input events.
            static const wl_seat_listener listener {
                [](void*, wl_seat*, uint32_t) {},
                [](void*, wl_seat*, const char*) {}
            };
            if (self._seat) wl_seat_add_listener(self._seat, &listener, &self);
        } else if (!self._notifier && std::strcmp(interface, ext_idle_notifier_v1_interface.name) == 0) {
            self._notifier = static_cast<ext_idle_notifier_v1*>(wl_registry_bind(
                registry, name, &ext_idle_notifier_v1_interface, std::min(version, uint32_t(2))));
            self._notifierName = name;
        }
        self.arm();
    }

    static void removed(void* data, wl_registry*, uint32_t name)
    {
        auto& self = *static_cast<WaylandIdleSource*>(data);
        if (name == self._seatName || name == self._notifierName)
            self._invalid = true;
    }

    static void synced(void* data, wl_callback* callback, uint32_t)
    {
        auto& self = *static_cast<WaylandIdleSource*>(data);
        wl_callback_destroy(callback);
        self._sync = nullptr;
        self._lastSync = self._now;
        if (self._probe && self._probeSince < 0)
            self._probeSince = self._now;
        if (self._syncObservesWatch)
            self._evidence.confirm(self._now);
        if (!self._notification)
            self._invalid = true; // No idle protocol or usable seat.
    }

    static void idled(void* data, ext_idle_notification_v1* watch)
    {
        auto& self = *static_cast<WaylandIdleSource*>(data);
        if (watch == self._probe) {
            // A confirming notification must not restart the idle interval.
            ext_idle_notification_v1_destroy(watch);
            self._probe = nullptr;
            return;
        }
        self._evidence.idled(self._now);
    }

    static void resumed(void* data, ext_idle_notification_v1*)
    {
        static_cast<WaylandIdleSource*>(data)->_evidence.resumed();
    }

    wl_display* _display = nullptr;
    wl_registry* _registry = nullptr;
    wl_seat* _seat = nullptr;
    ext_idle_notifier_v1* _notifier = nullptr;
    ext_idle_notification_v1* _notification = nullptr;
    ext_idle_notification_v1* _probe = nullptr;
    qint64 _probeSince = -1;
    wl_callback* _sync = nullptr;
    uint32_t _seatName = 0, _notifierName = 0;
    qint64 _now = 0, _retryAt = 0, _connectedAt = 0, _lastSync = -1;
    bool _syncObservesWatch = false, _invalid = false;
    WaylandIdleEvidence _evidence;
};
#endif

#ifdef MATTERLEAST_HAVE_MUTTER_IDLE
// Mutter exposes idle milliseconds rather than threshold notifications.
// Never block the UI or reuse a stale active sample after a bus failure.
class MutterIdleSource
{
public:
    qint64 sample(qint64 now)
    {
        if (_pending && _pending->isFinished()) {
            const QDBusPendingReply<qulonglong> reply(*_pending);
            _pending.reset();
            if (reply.isError() || reply.value() > qulonglong(std::numeric_limits<qint64>::max())) {
                _lastIdle = -1;
                _retryAt = now + 30000;
            } else {
                _lastIdle = qint64(reply.value());
                _sampleAt = now;
            }
        }
        if (!_pending && now >= _retryAt) {
            auto message = QDBusMessage::createMethodCall(
                QStringLiteral("org.gnome.Mutter.IdleMonitor"),
                QStringLiteral("/org/gnome/Mutter/IdleMonitor/Core"),
                QStringLiteral("org.gnome.Mutter.IdleMonitor"),
                QStringLiteral("GetIdletime"));
            message.setAutoStartService(false);
            _pending.emplace(QDBusConnection::sessionBus().asyncCall(message, 1000));
        }
        const qint64 age = now - _sampleAt;
        return _lastIdle >= 0 && age >= 0 && age <= 3000
            && _lastIdle <= std::numeric_limits<qint64>::max() - age
            ? _lastIdle + age : -1;
    }

private:
    std::optional<QDBusPendingCall> _pending;
    qint64 _lastIdle = -1, _sampleAt = 0, _retryAt = 0;
};
#endif

class LinuxIdleProvider
{
public:
    LinuxIdleProvider() { _clock.start(); }

    qint64 sample()
    {
        const auto now = _clock.elapsed();
#ifdef MATTERLEAST_HAVE_WAYLAND_IDLE
        const auto waylandIdle = _wayland.sample(now);
        if (waylandIdle >= 0) {
            if (!_reportedWayland) {
                qInfo("MatterLeast presence: using Wayland ext-idle-notify-v1");
                _reportedWayland = true;
            }
            return waylandIdle;
        }
#endif
#ifdef MATTERLEAST_HAVE_MUTTER_IDLE
        const auto mutterIdle = _mutter.sample(now);
        if (mutterIdle >= 0) {
            if (!_reportedMutter) {
                qInfo("MatterLeast presence: using Mutter IdleMonitor D-Bus");
                _reportedMutter = true;
            }
            return mutterIdle;
        }
#endif
        if (!_reportedFallback) {
            qInfo("MatterLeast presence: global idle unavailable or not yet known; using local Qt input only");
            _reportedFallback = true;
        }
        Q_UNUSED(now);
        return -1;
    }

private:
    QElapsedTimer _clock;
    bool _reportedFallback = false;
#ifdef MATTERLEAST_HAVE_WAYLAND_IDLE
    WaylandIdleSource _wayland;
    bool _reportedWayland = false;
#endif
#ifdef MATTERLEAST_HAVE_MUTTER_IDLE
    MutterIdleSource _mutter;
    bool _reportedMutter = false;
#endif
};

} // namespace

std::function<qint64()> makeWaylandIdleProvider()
{
    auto provider = std::make_shared<LinuxIdleProvider>();
    return [provider] { return provider->sample(); };
}

} // namespace Mattermost

#endif // Q_OS_LINUX
