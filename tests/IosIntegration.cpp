// SPDX-License-Identifier: MIT
// Linked only into the simulator integration build.
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSqlDatabase>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTimer>

static void startSimulatorCheck()
{
    auto* timer = new QTimer(QCoreApplication::instance());
    QObject::connect(timer, &QTimer::timeout, timer, [timer] {
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* root = qobject_cast<QQuickWindow*>(window);
            if (!root || !root->isExposed() || !root->property("catalogReady").toBool())
                continue;
            auto* server = root->findChild<QQuickItem*>(QStringLiteral("loginServerField"));
            auto* mode = root->findChild<QQuickItem*>(QStringLiteral("loginPersonalAccessTokenCheck"));
            auto* secret = root->findChild<QQuickItem*>(QStringLiteral("loginSecretField"));
            if (!server || !server->isVisible() || server->width() <= 0 || !mode || !secret)
                continue;
            timer->stop();
            auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ios-test"));
            db.setDatabaseName(QStringLiteral(":memory:"));
            if (!db.open() || !QSslSocket::supportsSsl())
                qFatal("iOS SQL or TLS plugin unavailable");
            secret->setProperty("text", QStringLiteral("synthetic"));
            if (secret->property("text").toString() != QStringLiteral("synthetic"))
                qFatal("Failed to populate the password field");
            mode->setProperty("checked", true);
            if (!secret->property("personalAccessToken").toBool()
                || !secret->property("text").toString().isEmpty())
                qFatal("Login mode switch failed");
            QFile result(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                         + QStringLiteral("/integration.txt"));
            if (!result.open(QIODevice::WriteOnly) || result.write("PASS") != 4)
                qFatal("Failed to record simulator check");
            result.close();
            return;
        }
    });
    timer->start(200);
}

static void queueSimulatorCheck()
{
    // During QGuiApplication construction the iOS dispatcher cannot register timers yet.
    QMetaObject::invokeMethod(QCoreApplication::instance(), &startSimulatorCheck, Qt::QueuedConnection);
}

Q_COREAPP_STARTUP_FUNCTION(queueSimulatorCheck)
