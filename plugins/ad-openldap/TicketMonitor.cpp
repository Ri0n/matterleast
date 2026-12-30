// SPDX-License-Identifier: MIT
#include "TicketMonitor.h"
#include "Client.h"
#include <QFileInfo>
#ifdef QT_DBUS_LIB
#include <QDBusConnection>
#endif

TicketMonitor::TicketMonitor(QThreadPool& pool, QObject* parent)
    : QObject(parent), worker(pool)
{
    debounce.setSingleShot(true);
    debounce.setInterval(250);
    connect(&debounce, &QTimer::timeout, this, &TicketMonitor::check);
    connect(&fallback, &QTimer::timeout, this, &TicketMonitor::check);
    fallback.start(60000);
    connect(&watcher, &QFileSystemWatcher::fileChanged, this, &TicketMonitor::schedule);
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        // A shared temporary directory may change frequently.
        if (QFileInfo::exists(file)) schedule();
    });
#ifdef QT_DBUS_LIB
    auto bus = QDBusConnection::sessionBus();
    const auto service = QStringLiteral("org.gnome.KrbAuthDialog");
    for (const auto* signal : {"krb_tgt_acquired", "krb_tgt_renewed", "krb_tgt_expired"})
        bus.connect(service, QStringLiteral("/org/gnome/KrbAuthDialog"), service,
                    QString::fromLatin1(signal), this, SLOT(schedule()));
#endif
    check();
}

void TicketMonitor::schedule()
{
    if (!debounce.isActive()) debounce.start();
}

void TicketMonitor::watch(const QString& path)
{
    if (file != path) {
        if (!watcher.files().isEmpty()) watcher.removePaths(watcher.files());
        if (!watcher.directories().isEmpty()) watcher.removePaths(watcher.directories());
        file = path;
    }
    if (file.isEmpty() || !watcher.files().isEmpty()) return;
    // kinit may replace the inode. Watch the parent only while the file is missing.
    if (watcher.addPath(file)) {
        if (!watcher.directories().isEmpty()) watcher.removePaths(watcher.directories());
    } else if (watcher.directories().isEmpty()) {
        watcher.addPath(QFileInfo(file).absolutePath());
    }
}

void TicketMonitor::check()
{
    if (running) {
        again = true;
        return;
    }
    running = true;
    worker.start(QRunnable::create([this] {
        OpenLdapAd::TicketInfo info;
        std::string realm, user;
        const bool valid = OpenLdapAd::currentTicket(realm, user, &info);
        QMetaObject::invokeMethod(this, [this, info, valid, realm, user] {
            running = false;
            if (again) {
                again = false;
                schedule();
            }
            watch(QString::fromLocal8Bit(info.file.c_str()));
            const auto newDomain = valid ? QString::fromStdString(realm) : QString();
            const auto newLogin = valid ? QString::fromStdString(user) : QString();
            // Initial login already probes AD. Ignore service-ticket writes.
            const bool notify = initialized && valid && (domain != newDomain || login != newLogin
                || start != info.start || end != info.end);
            initialized = true;
            domain = newDomain;
            login = newLogin;
            start = info.start;
            end = info.end;
            if (notify) emit available(domain, login);
        }, Qt::QueuedConnection);
    }));
}
