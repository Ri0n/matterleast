#include "UserActivityMonitor.h"

#include <utility>
#include <QDateTime>

#include "application/ApplicationRuntime.h"
#include "Backend.h"
#include "AccountManager.h"
#include "WebSocketConnector.h"

namespace Mattermost {

UserActivityMonitor::UserActivityMonitor(ApplicationRuntime* runtime)
    : _runtime(runtime)
{
    _clock.start();
    _sampleTimer.setInterval(1000);
    _sampleTimer.setTimerType(Qt::CoarseTimer);
    connect(&_sampleTimer, &QTimer::timeout, this, &UserActivityMonitor::sample);
    connect(&_runtime->accounts(), &AccountManager::accountUnregistered, this,
            [this](Backend* backend) { _accountPolicies.remove(backend); });
    _sampleTimer.start();
}

void UserActivityMonitor::recordInput()
{
    _lastInputMs = _clock.elapsed();
}

void UserActivityMonitor::forgetInput()
{
    _lastInputMs = -1;
    _accountPolicies.clear();
}

void UserActivityMonitor::setIdleTimeProvider(IdleTimeProvider provider)
{
    _idleTimeProvider = std::move(provider);
    _lastSampleWallMs = 0;
}

qint64 UserActivityMonitor::idleTimeMs() const
{
    const qint64 idle = _idleTimeProvider ? _idleTimeProvider() : -1;
    if (idle >= 0)
        return idle;
    // Never infer activity from an open window or WebSocket heartbeats.
    return _lastInputMs < 0 ? -1 : _clock.elapsed() - _lastInputMs;
}

void UserActivityMonitor::sample()
{
    // Desktop only. A suspend can pause the monotonic clock and delivers
    // no missed timer ticks. Feed one hint into the normal account recovery
    // path before sampling activity, without treating a wake as user input.
    if (_idleTimeProvider) {
        const auto wallMs = QDateTime::currentMSecsSinceEpoch();
        const auto previous = std::exchange(_lastSampleWallMs, wallMs);
        if (previous && wallMs - previous >= WebSocketConnector::HeartbeatReplyTimeoutMs)
            _runtime->accounts().onNetworkChanged();
    }
    const qint64 now = _clock.elapsed();
    const qint64 idle = idleTimeMs();
    // Query actual input/idle only once per process. Each session has its
    // own 60-second WS heartbeat cadence and connection-recovery state;
    // selecting a different workspace must not make a background account
    // look idle or spam active-status frames.
    for (Backend* backend : _runtime->accounts().registeredBackends()) {
        const bool connected = backend->webSocketConnectionState()
            == WebSocketConnector::ConnectionState::Connected;
        if (_accountPolicies[backend].shouldSendActive(now, idle, connected))
            backend->reportUserActivity(true);
    }
}

} // namespace Mattermost
