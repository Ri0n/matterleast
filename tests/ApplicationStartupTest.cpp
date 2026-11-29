/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */

#include <QtTest>
#include <QStandardPaths>

#include "application/ApplicationRuntime.h"
#include "backend/AccountManager.h"
#include "options/MLOptions.h"

using namespace Mattermost;

class ApplicationStartupTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("application-startup-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

    void init()
    {
        auto* options = MLOptions::instance();
        options->setValue<QByteArray>(QStringLiteral("workspaces/layout"), {});
        options->setValue<int>(QStringLiteral("migrations/version"), 0);
        options->setValue<QString>(QStringLiteral("domain"), {});
        options->setValue<QString>(QStringLiteral("username"), {});
        options->setValue<QString>(QStringLiteral("token"), {});
    }

    void runtimeOwnsServicesAndPreservesPluginLookup()
    {
        QVERIFY(!PluginManager::instance());
        QStringList destructionOrder;
        {
            ApplicationRuntime runtime(QCoreApplication::instance());
            QCOMPARE(runtime.accounts().parent(), static_cast<QObject*>(&runtime));
            QCOMPARE(runtime.plugins().parent(), static_cast<QObject*>(&runtime));
            QCOMPARE(runtime.startup().parent(), static_cast<QObject*>(&runtime));
            QCOMPARE(PluginManager::instance(), &runtime.plugins());

            connect(&runtime.startup(), &QObject::destroyed, this, [&] {
                destructionOrder.append(QStringLiteral("startup"));
            });
            connect(&runtime.plugins(), &QObject::destroyed, this, [&] {
                destructionOrder.append(QStringLiteral("plugins"));
            });
            connect(&runtime.accounts(), &QObject::destroyed, this, [&] {
                destructionOrder.append(QStringLiteral("accounts"));
            });
            QSignalSpy loaded(&runtime.startup(), &ApplicationStartup::catalogLoaded);
            runtime.startup().start();
            QCOMPARE(loaded.count(), 1);
            QVERIFY(loaded.first().first().toBool());
            QVERIFY(runtime.accounts().empty());
        }
        QCOMPARE(destructionOrder, QStringList({QStringLiteral("startup"),
                 QStringLiteral("plugins"), QStringLiteral("accounts")}));
        QVERIFY(!PluginManager::instance());
    }

    void invalidCatalogPreserved()
    {
        auto* options = MLOptions::instance();
        const QByteArray invalid("invalid json");
        options->setValue<QByteArray>(QStringLiteral("workspaces/layout"), invalid);
        AccountManager accounts;
        ApplicationStartup startup(accounts);
        QSignalSpy loaded(&startup, &ApplicationStartup::catalogLoaded);
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        startup.start();
        QCOMPARE(loaded.count(), 1);
        QCOMPARE(loaded.first().first().toBool(), false);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(ready.count(), 0);
        QVERIFY(accounts.invalidCatalog());
        QCOMPARE(options->value<QByteArray>(QStringLiteral("workspaces/layout")), invalid);
        QCOMPARE(options->value<int>(QStringLiteral("migrations/version")), 0);
    }

    void emptyCatalogPresentedBeforeMigration()
    {
        auto* options = MLOptions::instance();
        AccountManager accounts;
        ApplicationStartup startup(accounts);
        int calls = 0;
        connect(&startup, &ApplicationStartup::catalogLoaded, this, [&](bool valid) {
            QVERIFY(valid);
            QVERIFY(accounts.empty());
            QCOMPARE(options->value<int>(QStringLiteral("migrations/version")), 0);
            ++calls;
        });
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        startup.start();
        QCOMPARE(calls, 1);
        QCOMPARE(options->value<int>(QStringLiteral("migrations/version")),
                 MigrationManager::LatestVersion);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(ready.count(), 0);
        startup.start();
        QCOMPARE(calls, 1);
    }

    void unsupportedVersionDoesNotRestore()
    {
        auto* options = MLOptions::instance();
        options->setValue<int>(QStringLiteral("migrations/version"),
                               MigrationManager::LatestVersion + 1);
        AccountManager accounts;
        ApplicationStartup startup(accounts);
        QStringList events;
        connect(&startup, &ApplicationStartup::catalogLoaded, this, [&](bool valid) {
            QVERIFY(valid);
            events.append(QStringLiteral("catalog"));
        });
        connect(&startup, &ApplicationStartup::migrationFailed, this,
                [&](ApplicationStartup::MigrationError error) {
            QVERIFY(error == ApplicationStartup::MigrationError::UnsupportedVersion);
            events.append(QStringLiteral("unsupported"));
        });
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        startup.start();
        QCOMPARE(events, QStringList({QStringLiteral("catalog"), QStringLiteral("unsupported")}));
        QCOMPARE(ready.count(), 0);
        QCOMPARE(options->value<int>(QStringLiteral("migrations/version")),
                 MigrationManager::LatestVersion + 1);
    }

    void incompleteLegacyCredentialsRemainAvailable()
    {
        auto* options = MLOptions::instance();
        options->setValue<QString>(QStringLiteral("token"), QStringLiteral("test-token"));
        AccountManager accounts;
        ApplicationStartup startup(accounts);
        QSignalSpy loaded(&startup, &ApplicationStartup::catalogLoaded);
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        startup.start();
        QCOMPARE(loaded.count(), 1);
        QVERIFY(loaded.first().first().toBool());
        QVERIFY(accounts.empty());
        QCOMPARE(failed.count(), 0);
        QCOMPARE(ready.count(), 0);
        QCOMPARE(options->value<int>(QStringLiteral("migrations/version")), 0);
        QCOMPARE(options->value<QString>(QStringLiteral("token")), QStringLiteral("test-token"));
    }

    void existingCatalogWithoutCredentialsRemainsUsable()
    {
        WorkspaceLayout layout;
        layout.accounts = {{QStringLiteral("account"), QStringLiteral("Test account")}};
        layout.profiles = {{QStringLiteral("profile"), QStringLiteral("Test profile"),
                            {QStringLiteral("account")}}};
        layout.views = {{QStringLiteral("view"), QStringLiteral("profile"),
                         QStringLiteral("Test view"), {QStringLiteral("account")}}};
        layout.activeViewId = QStringLiteral("view");
        QVERIFY(layout.validate());
        auto* options = MLOptions::instance();
        options->setValue<QByteArray>(QStringLiteral("workspaces/layout"), layout.toJson());
        options->setValue<int>(QStringLiteral("migrations/version"), MigrationManager::LatestVersion);

        AccountManager accounts;
        ApplicationStartup startup(accounts);
        connect(&startup, &ApplicationStartup::catalogLoaded, this, [&](bool valid) {
            QVERIFY(valid);
            QCOMPARE(accounts.selectedAccountId(), QStringLiteral("account"));
        });
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        startup.start();
        QVERIFY(!accounts.empty());
        QCOMPARE(accounts.selectedAccountId(), QStringLiteral("account"));
        QVERIFY(!accounts.activeBackend());
        QCOMPARE(ready.count(), 0);
        QCOMPARE(failed.count(), 0);
    }
};

QTEST_GUILESS_MAIN(ApplicationStartupTest)
#include "ApplicationStartupTest.moc"
