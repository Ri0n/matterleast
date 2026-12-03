#pragma once

#include <memory>
#include <QObject>

class QSocketNotifier;

namespace Mattermost {

// Optional desktop Linux route observation, independent of account policy.
class LinuxRouteChangeObserver final : public QObject
{
    Q_OBJECT
public:
    LinuxRouteChangeObserver();
    ~LinuxRouteChangeObserver() override;

signals:
    void routesChanged();

private:
    int _fd = -1;
    std::unique_ptr<QSocketNotifier> _notifier;
};

} // namespace Mattermost
