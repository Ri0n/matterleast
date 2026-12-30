#pragma once

#include <QGuiApplication>
#include <QVariantMap>
#include <QtDBus/QDBusConnection>
#include <QtDBus/QDBusMessage>

namespace Mattermost {

inline bool sendLauncherUpdate(const QVariantMap& properties)
{
    const QString desktopId = QGuiApplication::desktopFileName();
    if (desktopId.isEmpty()) {
        return false;
    }

    // Plasma's task manager listens to this launcher update independently
    // of KWin's window activation protocol.
    auto message = QDBusMessage::createSignal(
        QStringLiteral("/com/canonical/Unity/LauncherEntry"),
        QStringLiteral("com.canonical.Unity.LauncherEntry"),
        QStringLiteral("Update"));
    message << QStringLiteral("application://%1.desktop").arg(desktopId) << properties;
    return QDBusConnection::sessionBus().send(message);
}

inline QVariantMap launcherBadgeProperties(qint64 count)
{
    return {{QStringLiteral("count"), count},
            {QStringLiteral("count-visible"), count > 0}};
}

} // namespace Mattermost
