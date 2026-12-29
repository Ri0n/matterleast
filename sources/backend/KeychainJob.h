#pragma once

#include <QCoreApplication>
#include <QTimer>
#include <functional>
#include <utility>

#if __has_include(<qtkeychain/keychain.h>)
#include <qtkeychain/keychain.h>
#elif QT_VERSION_MAJOR == 5
#include <qt5keychain/keychain.h>
#else
#include <qt6keychain/keychain.h>
#endif

#ifdef MATTERLEAST_CHECK_SECRET_SERVICE
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QElapsedTimer>
#include <QPointer>
#endif

namespace Mattermost {
namespace KeychainJob {

#ifdef MATTERLEAST_CHECK_SECRET_SERVICE
// libsecret can block the GUI in StartServiceByName even for an async job.
// Share one activation attempt across all accounts and local content keys.
inline void checkService(QObject* context, std::function<void(bool)> ready)
{
    static QElapsedTimer failure;
    static QDBusPendingCallWatcher* pending = nullptr;
    if (failure.isValid() && failure.elapsed() < 30000) {
        QTimer::singleShot(0, context, [ready = std::move(ready)] { ready(false); });
        return;
    }
    if (!pending) {
        // A disconnected bus can return an invalid pending call that never
        // emits finished(), leaving login and the local session offer stuck.
        const auto bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) {
            QTimer::singleShot(0, context, [ready = std::move(ready)] { ready(false); });
            return;
        }
        const auto ping = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.secrets"), QStringLiteral("/org/freedesktop/secrets"),
            QStringLiteral("org.freedesktop.DBus.Peer"), QStringLiteral("Ping"));
        pending = new QDBusPendingCallWatcher(
            bus.asyncCall(ping, 2000), QCoreApplication::instance());
        QObject::connect(pending, &QDBusPendingCallWatcher::finished, pending,
                         [](QDBusPendingCallWatcher* watcher) {
            pending = nullptr;
            watcher->deleteLater();
            const QDBusPendingReply<> reply = *watcher;
            const auto error = reply.error();
            // A missing Secret Service may still allow QtKeychain to use KWallet.
            if (error.type() == QDBusError::NoReply || error.type() == QDBusError::Timeout
                || error.type() == QDBusError::TimedOut || error.type() == QDBusError::Disconnected) {
                failure.start();
                qWarning("Secret Service did not respond, deferring keyring access for 30 seconds");
            } else {
                failure.invalidate();
            }
        });
    }
    QObject::connect(pending, &QDBusPendingCallWatcher::finished, context,
                     [ready = std::move(ready)] { ready(!failure.isValid()); });
}
#endif

// Keep jobs alive independently of the account. Only the completion belongs
// to the caller. A null result means that activation failed before job start.
inline void start(QKeychain::Job* job, QObject* context,
                  std::function<void(QKeychain::Job*)> done = {})
{
    job->setInsecureFallback(false);
#ifdef MATTERLEAST_CHECK_SECRET_SERVICE
    checkService(job, [job, receiver = QPointer<QObject>(context), done = std::move(done)](bool available) {
        if (!available) {
            job->deleteLater();
            if (receiver && done) done(nullptr);
            return;
        }
        if (receiver && done)
            QObject::connect(job, &QKeychain::Job::finished, receiver.data(), done);
        job->start();
    });
#else
    if (done)
        QObject::connect(job, &QKeychain::Job::finished, context, done);
    job->start();
#endif
}

} // namespace KeychainJob
} // namespace Mattermost
