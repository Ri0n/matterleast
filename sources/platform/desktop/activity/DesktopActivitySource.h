#pragma once

#include <QObject>
#include <QPointer>

class QEvent;

namespace Mattermost {

class UserActivityMonitor;

// Desktop-only observation of Qt input and native whole-desktop idle time.
class DesktopActivitySource final : public QObject
{
    Q_OBJECT
public:
    static DesktopActivitySource& instance();
    ~DesktopActivitySource() override;
    void setMonitor(UserActivityMonitor* monitor);

signals:
    // Synchronous, borrowed event; receivers must not retain it.
    void mouseActivity(QObject* receiver, QEvent* event);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    explicit DesktopActivitySource(QObject* parent);
    static qint64 systemIdleTimeMs();

    QPointer<UserActivityMonitor> _monitor;
};

} // namespace Mattermost
