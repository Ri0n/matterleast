// SPDX-License-Identifier: MIT
#include "options/MLOptions.h"
#include "update/UpdateTrustPolicy.h"
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTimer>
#ifdef Q_OS_ANDROID
#include "mobile/AndroidUpdates.h"
#include <QWindow>
#include <android/log.h>
#else
#include "update/DesktopUpdateController.h"
#include "update/mac/StartupAck.h"
#include <cstdio>
#include <cstdlib>
#endif

using namespace Mattermost;
namespace {
void report(const QString& message)
{
#ifdef Q_OS_ANDROID
    __android_log_print(ANDROID_LOG_INFO, "UpdateSmoke", "%s", qPrintable(message));
#else
    fprintf(stderr, "%s\n", qPrintable(message));
    QFile log(QCoreApplication::applicationDirPath() + "/../../../events");
    if (!log.open(QIODevice::Append)) qFatal("Cannot record test result");
    log.write(message.toUtf8() + '\n');
#endif
}

#ifdef Q_OS_ANDROID
void runAndroid(QGuiApplication& app)
{
    auto* updates = new AndroidUpdates(&app);
    updates->setAutomatic(false);
    QObject::connect(updates, &AndroidUpdates::changed, updates, [updates] {
        if (updates->busy()) return;
        report(updates->status());
        if (updates->ready() && updates->status().startsWith("Ready to install"))
            QTimer::singleShot(0, updates, &AndroidUpdates::install);
        else if (updates->available() && updates->status().startsWith("Update available"))
            QTimer::singleShot(0, updates, &AndroidUpdates::download);
    });
    QTimer::singleShot(1500, updates, &AndroidUpdates::checkNow);
}
#else
void runMac(QGuiApplication& app, bool retained)
{
    if (app.applicationVersion() == "2.0") {
        if (QFile::exists(app.applicationDirPath() + "/../Resources/fail-startup")) {
            report("forced early exit");
            std::_Exit(73);
        }
        acknowledgeMacUpdate(app);
        QTimer::singleShot(18000, &app, &QCoreApplication::quit);
        return;
    }
    if (retained) {
        report("rollback relaunched");
        QTimer::singleShot(0, &app, &QCoreApplication::quit);
        return;
    }
    app.setProperty("matterleast-build-id", QStringLiteral("v1.0"));
    auto* updates = new DesktopUpdateController(&app);
    QObject::connect(updates, &DesktopUpdateController::errorOccurred, &app, [](const QString& error) {
        report("failure " + error);
        QCoreApplication::exit(1);
    });
    QObject::connect(updates, &DesktopUpdateController::updatePrepared, updates,
                     &DesktopUpdateController::startUpdateAndRestart, Qt::QueuedConnection);
    QTimer::singleShot(0, updates, &DesktopUpdateController::checkNow);
}
#endif
} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("UpdateSmoke"));
    app.setApplicationName(QStringLiteral("Probe-" PROBE_TOKEN));
    app.setApplicationVersion(QStringLiteral(PROBE_VERSION));
    auto* settings = MLOptions::instance();
    QString key = QStringLiteral("probe/marker");
#ifdef Q_OS_MACOS
    key += QDir(app.applicationDirPath() + "/../../..").canonicalPath();
#endif
    const QString token = QStringLiteral(PROBE_TOKEN);
    const bool retained = settings->value<QString>(key) == token;
    report(QStringLiteral("launch " PROBE_VERSION " ") + (retained ? "retained" : "fresh"));
    if (app.applicationVersion() == "1.0" && !retained) settings->setValue(key, token);
    if (!settings->persistenceHealthy() || !updateManifestSignatureRequired()) return 2;
    const auto ca = QSslCertificate::fromPath(QStringLiteral(":/ca.pem"));
    if (ca.isEmpty()) { report("missing test CA"); return 3; }
    auto ssl = QSslConfiguration::defaultConfiguration();
    ssl.setCaCertificates(ca);
    QSslConfiguration::setDefaultConfiguration(ssl);
#ifdef Q_OS_ANDROID
    QWindow window;
    window.show();
    runAndroid(app);
#else
    runMac(app, retained);
#endif
    return app.exec();
}
