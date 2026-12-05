// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QList>
#include "notifications/NotificationTarget.h"

namespace Mattermost {

class MobileController;

// Process-local OS delivery and bounded call actions. Tokens never contain server identifiers,
// and cannot survive replacement of the originating authenticated session.
class AndroidNotifications final : public QObject
{
    Q_OBJECT
public:
    explicit AndroidNotifications(MobileController& controller);
    ~AndroidNotifications() override;
    void deliver(const QString& title, const QString& body, const NotificationTarget& target,
                 int callTimeoutMs = 0);
    void clearSession(const QObject& session);
    void clearCall(const QObject& session, const QString& callId);
    Q_INVOKABLE void requestPermission();
    void opened(const QString& token);

signals:
    void callActionRequested(const NotificationTarget& target, const QString& action);

private:
    void remove(const QString& token);
    void consumeOpen();
    bool expiredCall(const QString& token) const;
    MobileController& controller_;
    QMap<QString, NotificationTarget> targets_;
    QMap<QString, qint64> callDeadlines_;
    QList<QString> order_;
    QString pendingOpen_;
    QString pendingAction_;
};

} // namespace Mattermost
