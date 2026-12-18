/**
 * @file NotificationManager.h
 * @brief Desktop notifications with per-notification activation targets.
 */

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include "NotificationTarget.h"

#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
#include <QMap>
#endif

class QSystemTrayIcon;
class QWidget;
class QTimer;
class QSoundEffect;

namespace Mattermost {

class NotificationManager : public QObject {
    Q_OBJECT
public:
    static NotificationManager& instance(QSystemTrayIcon& trayIcon);
    ~NotificationManager() override;

    // The Qt system tray fallback cannot set per-notification sound hints.
    bool supportsMessageSoundControl() const;

    void show(const QString& title, const QString& body, const NotificationTarget& target);
    void closeIncomingCall(QObject& accountSession, const QString& callId);
    void clearAccountSession(QObject& accountSession);
    void requestTaskbarAttention(QWidget& window);
    void setRinging(bool ringing);

signals:
    void activated(const NotificationTarget& target);
    void incomingCallAnswered(const NotificationTarget& target, bool accept);

private slots:
    void onFallbackMessageClicked();

#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
    void onActionInvoked(uint notificationId, const QString& actionKey);
    void onNotificationClosed(uint notificationId, uint reason);
#endif

private:
    explicit NotificationManager(QSystemTrayIcon& trayIcon);
#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
    bool showFreedesktop(const QString& title, const QString& body,
                         const NotificationTarget& target);
    void clearLauncherUrgency();
    bool freedesktopActionsSupported;
    bool freedesktopSoundSupported = false;
    bool launcherUrgent = false;
    QMap<uint, NotificationTarget> freedesktopTargets;
#endif

    QSystemTrayIcon& trayIcon;
    NotificationTarget fallbackTarget;
    QTimer* ringtoneTimer_ = nullptr;
    QSoundEffect* ringtone_ = nullptr;
};

} // namespace Mattermost
