#pragma once

#include <QObject>

class QEvent;

namespace Mattermost {

class UserActivityMonitor;

// Desktop-only observation of Qt input and native whole-desktop idle time.
class DesktopActivitySource final : public QObject
{
public:
    explicit DesktopActivitySource(UserActivityMonitor& monitor);
    ~DesktopActivitySource() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    static qint64 systemIdleTimeMs();

    UserActivityMonitor& _monitor;
};

} // namespace Mattermost
