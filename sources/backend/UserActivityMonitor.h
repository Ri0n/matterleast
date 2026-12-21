#pragma once

#include <functional>

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QTimer>

#include "PresenceActivityPolicy.h"

namespace Mattermost {

class Backend;
class ApplicationRuntime;

// Shared presence reporting. Frontends supply actual input observations;
// an optional native idle source takes precedence over local input history.
class UserActivityMonitor final : public QObject
{
    Q_OBJECT
public:
    using IdleTimeProvider = std::function<qint64()>;

    explicit UserActivityMonitor(ApplicationRuntime* runtime);

    void recordInput();
    // Forget local input evidence when the mobile frontend leaves the foreground.
    void forgetInput();
    void setIdleTimeProvider(IdleTimeProvider provider);
    qint64 idleTimeMs() const;

private:
    void sample();

    ApplicationRuntime* const _runtime;
    QHash<Backend*, PresenceActivityPolicy> _accountPolicies;
    QTimer _sampleTimer;
    QElapsedTimer _clock;
    qint64 _lastSampleWallMs = 0;
    qint64 _lastInputMs = -1;
    IdleTimeProvider _idleTimeProvider;
};

} // namespace Mattermost
