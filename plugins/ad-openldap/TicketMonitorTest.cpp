// SPDX-License-Identifier: MIT
#include "TicketMonitor.h"
#include <QCoreApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QDateTime>
#include <cstdio>
#include <krb5.h>
#ifdef QT_DBUS_LIB
#include <QDBusConnection>
#include <QDBusMessage>
#endif

// Metadata only. No key, encoded ticket, KDC or domain is needed.
static bool writeCache(const QByteArray& name, krb5_timestamp expiry)
{
    krb5_context ctx = nullptr;
    krb5_ccache cache = nullptr;
    krb5_creds entry{};
    entry.times.endtime = expiry;
    if (krb5_init_context(&ctx)) return false;
    const bool ok = !krb5_cc_resolve(ctx, name.constData(), &cache)
        && !krb5_parse_name(ctx, "user-a@UNIT.INVALID", &entry.client)
        && !krb5_parse_name(ctx, "krbtgt/UNIT.INVALID@UNIT.INVALID", &entry.server)
        && !krb5_cc_initialize(ctx, cache, entry.client)
        && !krb5_cc_store_cred(ctx, cache, &entry);
    krb5_free_cred_contents(ctx, &entry);
    if (cache) krb5_cc_close(ctx, cache);
    krb5_free_context(ctx);
    return ok;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid()) return 1;
    const bool busTest = app.arguments().contains("--bus");
    const auto path = dir.filePath("cache").toLocal8Bit();
    const QByteArray cache = busTest ? QByteArray("MEMORY:monitor-test") : QByteArray("FILE:") + path;
    if (!qputenv("KRB5CCNAME", cache)) return 2;
#ifdef QT_DBUS_LIB
    const auto service = QStringLiteral("org.gnome.KrbAuthDialog");
    if (busTest && !QDBusConnection::sessionBus().registerService(service)) return 3;
#endif
    QThreadPool pool;
    pool.setMaxThreadCount(1);
    TicketMonitor monitor(pool, nullptr);
    QSignalSpy events(&monitor, &TicketMonitor::available);
    pool.waitForDone();
    QCoreApplication::processEvents();
    const auto replace = [&](krb5_timestamp expiry, const QString& signalName) {
#ifdef QT_DBUS_LIB
        if (busTest) {
            if (!writeCache(cache, expiry)) return false;
            auto signal = QDBusMessage::createSignal("/org/gnome/KrbAuthDialog", service, signalName);
            signal << QStringLiteral("user-a@UNIT.INVALID") << uint(expiry);
            return QDBusConnection::sessionBus().send(signal);
        }
#else
        Q_UNUSED(signalName)
#endif
        return writeCache(cache + ".new", expiry)
            && std::rename((path + ".new").constData(), path.constData()) == 0;
    };
    const auto now = krb5_timestamp(QDateTime::currentSecsSinceEpoch());
    int result = 0;
    if (!replace(now + 600, "krb_tgt_acquired") || !events.wait(5000)
        || events.first().at(0).toString() != "unit.invalid"
        || events.first().at(1).toString() != "user-a") result = 4;
    else if (!replace(now + 600, "krb_tgt_renewed") || events.wait(650)) result = 5;
    else if (!replace(now + 900, "krb_tgt_renewed") || !events.wait(5000)) result = 6;
    else if (!replace(now - 1, "krb_tgt_expired") || events.wait(650)) result = 7;
    else if (!replace(now + 900, "krb_tgt_acquired") || !events.wait(5000)) result = 8;
    pool.waitForDone();
    return result;
}
