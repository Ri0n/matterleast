#include "AttachmentPresentation.h"

#include <utility>

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>
#include <QUrl>
#include <QDebug>
#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#endif
#include <QMimeDatabase>
#include <QMimeType>
#include <QStyle>

namespace Mattermost::AttachmentPresentation {

FilePresentation describeFile(const QString& fileName)
{
    static QMimeDatabase mimeDatabase;

    const QMimeType mimeType =
        mimeDatabase.mimeTypeForFile(fileName, QMimeDatabase::MatchExtension);

    QIcon icon = QIcon::fromTheme(mimeType.iconName());
    if (icon.isNull()) {
        icon = QIcon::fromTheme(mimeType.genericIconName());
    }
    if (icon.isNull()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_FileIcon);
    }

    return {mimeType.name(), std::move(icon)};
}

void revealFile(const QString& path)
{
    const QFileInfo file(path);
    if (path.isEmpty() || !file.isFile()) return;
    const QString absolutePath = file.absoluteFilePath();
#ifdef Q_OS_WIN
    if (QProcess::startDetached(QStringLiteral("explorer.exe"),
                                {QStringLiteral("/select,") + QDir::toNativeSeparators(absolutePath)}))
        return;
#elif defined(Q_OS_MACOS)
    if (QProcess::startDetached(QStringLiteral("open"),
                                {QStringLiteral("-R"), absolutePath}))
        return;
#elif defined(MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS)
    // Use the application's own session bus and a typed array of URIs.
    // Launching host dbus-send from an AppImage can inherit incompatible
    // library paths; a successful process launch is not a successful reveal.
    auto bus = QDBusConnection::sessionBus();
    // FileManager1's StartupId is also an activation credential on Wayland.
    // Qt does not expose its token request through a portable public API.
    // Let QDesktopServices perform the user-initiated activation there,
    // rather than successfully selecting a file in an unfocused window.
    const bool wayland = QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
    if (bus.isConnected() && !wayland) {
        auto message = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.FileManager1"),
            QStringLiteral("/org/freedesktop/FileManager1"),
            QStringLiteral("org.freedesktop.FileManager1"),
            QStringLiteral("ShowItems"));
        message << QStringList{QUrl::fromLocalFile(absolutePath).toString(QUrl::FullyEncoded)}
                << QString();
        auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(message, 2000),
                                                    QCoreApplication::instance());
        QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                         [directory = file.absolutePath()](QDBusPendingCallWatcher* completed) {
            const QDBusPendingReply<> reply = *completed;
            if (reply.isError()) {
                qWarning().noquote() << "FileManager1.ShowItems:" << reply.error().message();
                if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory)))
                    qWarning().noquote() << "Could not open attachment directory:" << directory;
            }
            completed->deleteLater();
        });
        return;
    }
#endif
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath())))
        qWarning().noquote() << "Could not open attachment directory:" << file.absolutePath();
}

} // namespace Mattermost::AttachmentPresentation
