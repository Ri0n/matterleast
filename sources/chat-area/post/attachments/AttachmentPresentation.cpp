#include "AttachmentPresentation.h"

#include <utility>

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QTimer>
#include <QProcess>
#include <QPointer>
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
    if (bus.isConnected()) {
        const QUrl directory = QUrl::fromLocalFile(file.absolutePath());
        const auto select = [bus, uri = QUrl::fromLocalFile(absolutePath), directory](bool directoryOpened) {
            auto message = QDBusMessage::createMethodCall(
                QStringLiteral("org.freedesktop.FileManager1"),
                QStringLiteral("/org/freedesktop/FileManager1"),
                QStringLiteral("org.freedesktop.FileManager1"),
                QStringLiteral("ShowItems"));
            message << QStringList{uri.toString(QUrl::FullyEncoded)} << QString();
            auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(message, 2000),
                                                        QCoreApplication::instance());
            QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
                             [directory, directoryOpened](QDBusPendingCallWatcher* completed) {
                const QDBusPendingReply<> reply = *completed;
                if (reply.isError()) {
                    qWarning().noquote() << "FileManager1.ShowItems:" << reply.error().message();
                    if (!directoryOpened && !QDesktopServices::openUrl(directory))
                        qWarning().noquote() << "Could not open attachment directory:" << directory.toLocalFile();
                }
                completed->deleteLater();
            });
        };
        if (QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
            // Let Qt handle the user-initiated Wayland activation first.
            // Opening a directory alone may restore an unrelated selection.
            // Once the viewer loses activation, send the exact file URI.
            // A bounded timeout covers desktops that do not report focus loss.
            // Supersede an older reveal that has not sent its selection yet.
            static QPointer<QTimer> pending;
            if (pending) {
                pending->stop();
                pending->deleteLater();
            }
            auto* timer = new QTimer(QCoreApplication::instance());
            pending = timer;
            timer->setSingleShot(true);
            QObject::connect(timer, &QTimer::timeout, timer, [timer, select] {
                timer->stop();
                select(true);
                timer->deleteLater();
            });
            QObject::connect(qGuiApp, &QGuiApplication::applicationStateChanged, timer,
                             [timer](Qt::ApplicationState state) {
                if (state != Qt::ApplicationActive && timer->isActive())
                    timer->start(0);
            });
            timer->start(1000);
            if (!QDesktopServices::openUrl(directory)) {
                timer->stop();
                timer->deleteLater();
                select(false);
            }
        } else {
            select(false);
        }
        return;
    }
#endif
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath())))
        qWarning().noquote() << "Could not open attachment directory:" << file.absolutePath();
}

} // namespace Mattermost::AttachmentPresentation
