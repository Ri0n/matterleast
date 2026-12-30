// SPDX-License-Identifier: MIT
#include "backend/LocalContentKeyStore.h"
#include "backend/SessionTokenStore.h"
#include "config/Config.h"
#include "options/DownloadLocation.h"
#include "options/MLOptions.h"
#include "options/StorageProfile.h"

#include "backend/PostCacheService.h"
#include "terminal/ProfileLock.h"
#include <cstdio>
#include <QCryptographicHash>
#include <QFile>
#include <QTest>

using namespace Mattermost;

class StorageProfileTest : public QObject
{
    Q_OBJECT
    ProfileLock terminalLock;
    std::optional<QLockFile> desktopLock;
    const QString name = qEnvironmentVariable("ML_PROFILE");
    const QString action = qEnvironmentVariable("ML_ACTION");

private slots:
    void initTestCase()
    {
        QVERIFY(name == "desktop" || name == "default" || name == "lab-a");
        QVERIFY(action == "write" || action == "read" || action == "remove");
        QVERIFY(QFile::exists(QDir::home().filePath(".config/matterleast-tui.conf")));
        if (name == "desktop") {
            QCoreApplication::setOrganizationName("matterleast");
            QCoreApplication::setApplicationName("MatterLeast");
            QVERIFY(!StorageProfile::current().isolated());
            const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
            QVERIFY(QDir().mkpath(root));
            desktopLock.emplace(QDir(root).filePath("instance.lock"));
            QVERIFY(desktopLock->tryLock());
            QCOMPARE(StorageProfile::current().keychainService(), QStringLiteral("io.github.Ri0n.MatterLeast"));
            QCOMPARE(StorageProfile::current().keychainKey("old"), QStringLiteral("old"));
        } else {
            QVERIFY(StorageProfile::installTerminal(name));
            QVERIFY(StorageProfile::current().isolated());
            QCOMPARE(terminalLock.acquire(), ProfileLock::Result::Acquired);
        }
        const auto identity = QCoreApplication::applicationName();
        QVERIFY(!StorageProfile::installTerminal("other"));
        QCOMPARE(QCoreApplication::applicationName(), identity);
    }

    void files()
    {
        auto* options = MLOptions::instance();
        QVERIFY(!options->contains("test/fallback"));
        const QString option = QStringLiteral("test/probe");
        if (action == "write") {
            QVERIFY(!options->contains(option));
            options->setValue(option, name);
            QVERIFY(options->persistenceHealthy());
        }
        QCOMPARE(options->value<QString>(option), name);

        QStringList paths { Config::tempDirectory().absolutePath(), defaultDownloadLocation(),
            QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation),
            QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
            QStandardPaths::writableLocation(QStandardPaths::CacheLocation) };
        paths.removeDuplicates();
        for (const auto& path : paths) {
            QVERIFY(path.startsWith(QDir::homePath() + '/') || path.startsWith(QDir::tempPath() + '/'));
            QFile marker(QDir(path).filePath("sentinel"));
            if (action == "write") {
                QVERIFY(QDir().mkpath(path));
                QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::NewOnly));
                QCOMPARE(marker.write(name.toUtf8()), name.size());
                marker.close();
            }
            QVERIFY(marker.open(QIODevice::ReadOnly));
            QCOMPARE(marker.readAll(), name.toUtf8());
        }
    }

    void keyring()
    {
        if (qEnvironmentVariableIntValue("ML_TEST_KEYRING") != 1)
            QSKIP("Requires an isolated Secret Service session");
        QObject context;
        const QString server = QStringLiteral("https://example.invalid/");
        const QString user = QStringLiteral("synthetic");
        const auto keys = SessionTokenStore::keysFor({user, {}, server, user, user});
        if (action == "write") {
            bool written = false;
            SessionTokenStore::write(&context, keys.first(), name, [&](bool ok) { written = ok; });
            QTRY_VERIFY_WITH_TIMEOUT(written, 10000);
        } else if (action == "remove") {
            SessionTokenStore::remove(keys);
        }
        bool done = false;
        bool matched = false;
        using Status = SessionTokenStore::ReadStatus;
        SessionTokenStore::read(&context, keys, [&](Status status, const QString& token) {
            matched = action == "remove" ? status == Status::NotFound
                                         : status == Status::Found && token == name;
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
        QVERIFY(matched);

        QByteArray digest;
        LocalContentKeyStore::request(&context, [&](const QByteArray& key) {
            if (key.size() == 32)
                digest = QCryptographicHash::hash(key, QCryptographicHash::Sha256);
        });
        QTRY_VERIFY_WITH_TIMEOUT(!digest.isEmpty(), 10000);
        QFile marker(QDir::home().filePath(name));
        if (action == "write") {
            QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QCOMPARE(marker.write(digest), digest.size());
        } else {
            QVERIFY(marker.open(QIODevice::ReadOnly));
            QVERIFY(marker.readAll() == digest);
        }
    }

    void cleanupTestCase()
    {
        if (!qEnvironmentVariableIsSet("ML_HOLD_LOCK"))
            return;
        if (name == "default" && qEnvironmentVariableIntValue("ML_TEST_KEYRING") == 1) {
            // Exercise real legacy cache cleanup while the other owners are alive.
            PostCacheService cache;
        }
        std::puts("PROFILE_READY");
        std::fflush(stdout);
        QCOMPARE(std::getchar(), int('q'));
    }
};

QTEST_GUILESS_MAIN(StorageProfileTest)
#include "StorageProfileTest.moc"
