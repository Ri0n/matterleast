// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QVariant>
#include <QUrl>
#include "application/ApplicationRuntime.h"
#include "crypto/CryptoInitializer.h"
#include "build-config.h"

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("matterleast"));
    app.setApplicationName(QStringLiteral("MatterLeast"));
    app.setApplicationVersion(QStringLiteral(PROJECT_VER));
    Mattermost::initializeCrypto();
    Mattermost::ApplicationRuntime runtime;
    runtime.initialize();
    QQmlApplicationEngine engine;
    engine.setInitialProperties({
        {QStringLiteral("accounts"), QVariant::fromValue(
            static_cast<QAbstractItemModel*>(&runtime.accounts().listModel()))}
    });
    engine.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty())
        return 1;
    runtime.startup().start();
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &runtime, [&runtime] {
        runtime.accounts().persistViewSessions();
    });
    return app.exec();
}
