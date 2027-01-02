/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */

#include <QtTest>
#include <QStandardPaths>

#include "application/ApplicationRuntime.h"
#include "backend/AccountManager.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/UserPreferencesSync.h"
#include "backend/Storage.h"
#include "backend/AttachmentService.h"
#include "backend/ChannelReferenceService.h"
#include "backend/PostCreateService.h"
#include "backend/PostRepository.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/WebSocketEventHandler.h"
#include "backend/events/PostEvent.h"
#include "chat-area/AbstractPostSource.h"
#include "chat-area/post/PostPermalinkService.h"
#include "navigation/AppNavigationService.h"
#include "FakeMattermostServer.h"
#include "Settings.h"
#include <QEvent>
#include <QFile>
#include <QTemporaryDir>
#include <QWebSocket>
#include <QWebSocketServer>
#include "options/MLOptions.h"

using namespace Mattermost;
using namespace Mattermost::Test;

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
            ApplicationRuntime runtime;
            QVERIFY(!runtime.parent());
            QVERIFY(!runtime.accounts().parent());
            QVERIFY(!runtime.plugins().parent());
            QVERIFY(!runtime.startup().parent());
            QVERIFY(!runtime.activity().parent());
            QCOMPARE(PluginManager::instance(), &runtime.plugins());

            connect(&runtime.activity(), &QObject::destroyed, this, [&] {
                destructionOrder.append(QStringLiteral("activity"));
            });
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
        QCOMPARE(destructionOrder, QStringList({QStringLiteral("activity"), QStringLiteral("startup"),
                 QStringLiteral("plugins"), QStringLiteral("accounts")}));
        QVERIFY(!PluginManager::instance());
    }

    void activityUsesOnlyObservedInputOrNativeIdle()
    {
        ApplicationRuntime runtime;
        auto& activity = runtime.activity();
        QCOMPARE(activity.idleTimeMs(), qint64(-1));
        activity.setIdleTimeProvider([] { return qint64(-1); });
        QCOMPARE(activity.idleTimeMs(), qint64(-1));
        activity.setIdleTimeProvider([] { return qint64(123456); });
        QCOMPARE(activity.idleTimeMs(), qint64(123456));
        activity.recordInput();
        QCOMPARE(activity.idleTimeMs(), qint64(123456));
        activity.setIdleTimeProvider([] { return qint64(-1); });
        QVERIFY(activity.idleTimeMs() >= 0);
        activity.setIdleTimeProvider({});
        QVERIFY(activity.idleTimeMs() >= 0);
    }

    void invalidCatalogPreserved()
    {
        auto* options = MLOptions::instance();
        const QByteArray invalid("invalid json");
        options->setValue<QByteArray>(QStringLiteral("workspaces/layout"), invalid);
        ApplicationRuntime runtime;
        auto& accounts = runtime.accounts();
        auto& startup = runtime.startup();
        QSignalSpy loaded(&startup, &ApplicationStartup::catalogLoaded);
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        QSignalSpy first(&startup, &ApplicationStartup::firstAccountRequired);
        startup.start();
        QCOMPARE(first.count(), 0);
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
        ApplicationRuntime runtime;
        auto& accounts = runtime.accounts();
        auto& startup = runtime.startup();
        int calls = 0;
        connect(&startup, &ApplicationStartup::catalogLoaded, this, [&](bool valid) {
            QVERIFY(valid);
            QVERIFY(accounts.empty());
            QCOMPARE(options->value<int>(QStringLiteral("migrations/version")), 0);
            ++calls;
        });
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        QSignalSpy first(&startup, &ApplicationStartup::firstAccountRequired);
        connect(&startup, &ApplicationStartup::firstAccountRequired, this, [&] {
            QCOMPARE(calls, 1);
            QCOMPARE(options->value<int>(QStringLiteral("migrations/version")),
                     MigrationManager::LatestVersion);
        });
        startup.start();
        QCOMPARE(first.count(), 1);
        QCOMPARE(calls, 1);
        QCOMPARE(options->value<int>(QStringLiteral("migrations/version")),
                 MigrationManager::LatestVersion);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(ready.count(), 0);
        startup.start();
        QCOMPARE(calls, 1);
        QCOMPARE(first.count(), 1);
    }

    void unsupportedVersionDoesNotRestore()
    {
        auto* options = MLOptions::instance();
        options->setValue<int>(QStringLiteral("migrations/version"),
                               MigrationManager::LatestVersion + 1);
        ApplicationRuntime runtime;
        auto& startup = runtime.startup();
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
        QSignalSpy first(&startup, &ApplicationStartup::firstAccountRequired);
        startup.start();
        QCOMPARE(first.count(), 0);
        QCOMPARE(events, QStringList({QStringLiteral("catalog"), QStringLiteral("unsupported")}));
        QCOMPARE(ready.count(), 0);
        QCOMPARE(options->value<int>(QStringLiteral("migrations/version")),
                 MigrationManager::LatestVersion + 1);
    }

    void incompleteLegacyCredentialsRemainAvailable()
    {
        auto* options = MLOptions::instance();
        options->setValue<QString>(QStringLiteral("token"), QStringLiteral("test-token"));
        ApplicationRuntime runtime;
        auto& accounts = runtime.accounts();
        auto& startup = runtime.startup();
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

        ApplicationRuntime runtime;
        auto& accounts = runtime.accounts();
        auto& startup = runtime.startup();
        connect(&startup, &ApplicationStartup::catalogLoaded, this, [&](bool valid) {
            QVERIFY(valid);
            QCOMPARE(accounts.selectedAccountId(), QStringLiteral("account"));
        });
        QSignalSpy ready(&startup, &ApplicationStartup::activeBackendReady);
        QSignalSpy failed(&startup, &ApplicationStartup::migrationFailed);
        QSignalSpy first(&startup, &ApplicationStartup::firstAccountRequired);
        startup.start();
        QCOMPARE(first.count(), 0);
        QVERIFY(!accounts.empty());
        QCOMPARE(accounts.selectedAccountId(), QStringLiteral("account"));
        QVERIFY(!accounts.activeBackend());
        QCOMPARE(ready.count(), 0);
        QCOMPARE(failed.count(), 0);
    }

    void unavailableWebSocketRefreshesClosedChannelCountersWithoutHistory()
    {
        auto* options = MLOptions::instance();
        const QString key = QString::fromLatin1(REALTIME_FALLBACK_ACTIVITY_SECONDS);
        const int previous = options->value<int>(key, REALTIME_FALLBACK_ACTIVITY_SECONDS_DEFAULT);
        struct Restore {
            MLOptions* options;
            QString key;
            int previous;
            ~Restore() { options->setValue(key, previous); }
        } restore{options, key, previous};
        options->setValue(key, 1);

        FakeMattermostServer server(QByteArrayLiteral("fallback-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString teamId = QStringLiteral("fallback-team");
        const QString channelId = QStringLiteral("fallback-channel");
        server.ownTeams = QJsonArray{QJsonObject{{"id", teamId}, {"name", "fallback"}}};
        QJsonObject channel{{"id", channelId}, {"team_id", teamId}, {"type", "O"},
                            {"total_msg_count", 1}, {"last_post_at", 1000}};
        QJsonObject member{{"channel_id", channelId}, {"msg_count", 1},
                           {"last_viewed_at", 1000}, {"mention_count", 0}};
        server.ownChannels = QJsonArray{channel};
        server.ownMemberships = QJsonArray{member};
        AccountManager manager;
        auto* account = manager.createAccount();
        bool ready = false;
        account->login(credentials(server, QStringLiteral("fallback-token")), {},
                       [&](bool success, const QString&) { ready = success; },
                       Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        QTRY_VERIFY(account->backend()->accountCatalogReady());
        auto* stored = account->storage()->getChannelById(channelId);
        QVERIFY(stored);
        QCOMPARE(stored->total_msg_count, 1);
        channel.insert(QStringLiteral("total_msg_count"), 2);
        channel.insert(QStringLiteral("last_post_at"), 2000);
        member.insert(QStringLiteral("mention_count"), 1);
        server.ownChannels = QJsonArray{channel};
        server.ownMemberships = QJsonArray{member};
        QTRY_COMPARE(stored->total_msg_count, 2);
        QTRY_VERIFY(account->conversations().isChannelUnread(*stored));
        QTRY_VERIFY(account->conversations().hasUnreadMention(channelId));

        member.insert(QStringLiteral("msg_count"), 2);
        member.insert(QStringLiteral("last_viewed_at"), 2000);
        member.insert(QStringLiteral("mention_count"), 0);
        server.ownMemberships = QJsonArray{member};
        QTRY_VERIFY(!account->conversations().isChannelUnread(*stored));
        QVERIFY(!account->conversations().hasUnreadMention(channelId));
        QCOMPARE(server.historyRequests, 0);
    }

    void concurrentlyAuthenticatesTwoIndependentBackends()
    {
        FakeMattermostServer serverOne(QByteArrayLiteral("user-one"));
        FakeMattermostServer serverTwo(QByteArrayLiteral("user-two"));
        QVERIFY(serverOne.listen(QHostAddress::LocalHost));
        QVERIFY(serverTwo.listen(QHostAddress::LocalHost));

        AccountManager sessions;
        auto* accountOne = sessions.createAccount();
        auto* accountTwo = sessions.createAccount();
        const QString firstId = accountOne->id();
        QCOMPARE(sessions.account(firstId), accountOne);
        QCOMPARE(sessions.account(accountTwo->id()), accountTwo);
        QVERIFY(sessions.allAccounts().isEmpty());
        const auto loginOne = credentials(serverOne, QStringLiteral("token-one"));
        const auto loginTwo = credentials(serverTwo, QStringLiteral("token-two"));
        bool firstComplete = false, secondComplete = false;
        accountOne->login(loginOne, QStringLiteral("One"),
                          [&](bool ok, const QString&) { firstComplete = ok; },
                          Account::TokenPersistence::AlreadyStored);
        accountTwo->login(loginTwo, QStringLiteral("Two"),
                          [&](bool ok, const QString&) { secondComplete = ok; },
                          Account::TokenPersistence::AlreadyStored);
        QVERIFY(accountOne->loginInProgress() && accountTwo->loginInProgress());
        QCOMPARE(sessions.findChildren<Backend*>().size(), 2);
        QVERIFY(sessions.registeredBackends().isEmpty());
        QVERIFY(!accountOne->backend() && !accountTwo->backend());
        QVERIFY(!accountOne->record() && !accountTwo->record());

        QTRY_VERIFY(firstComplete && secondComplete);
        auto* backendOne = accountOne->backend();
        auto* backendTwo = accountTwo->backend();
        QVERIFY(backendOne && backendTwo);
        QCOMPARE(backendOne->networkSession().token(), loginOne.token);
        QCOMPARE(backendTwo->networkSession().token(), loginTwo.token);
        QCOMPARE(backendOne->getLoginUser().id, QStringLiteral("user-one"));
        QCOMPARE(backendTwo->getLoginUser().id, QStringLiteral("user-two"));
        QCOMPARE(accountOne->id(), firstId);
        QVERIFY(accountOne->record());
        QVERIFY(activateSimultaneousProfile(
            sessions, QStringList({accountOne->id(), accountTwo->id()})));
        QVERIFY(sessions.selectAccount(firstId));
        QCOMPARE(sessions.registeredBackends().size(), 2);
        const auto registered = sessions.registeredBackends();
        QCOMPARE(registered.size(), 2);
        QVERIFY(registered.contains(backendOne));
        QVERIFY(registered.contains(backendTwo));
        QCOMPARE(sessions.activeBackend(), backendOne);
        QCOMPARE(sessions.findAccount(serverOne.origin(), QStringLiteral("user-one")),
                 backendOne);
        QCOMPARE(sessions.findAccount(serverTwo.origin(), QStringLiteral("user-two")),
                 backendTwo);
        QCOMPARE(sessions.findAccount(serverOne.origin().chopped(1),
                                      QStringLiteral("user-one")), backendOne);
        QVERIFY(!sessions.findAccount(serverTwo.origin(), QStringLiteral("user-one")));
        QVERIFY(sessions.selectAccount(accountTwo->id()));
        QCOMPARE(sessions.activeBackend(), backendTwo);
        QVERIFY(sessions.selectAccount(accountOne->id()));
        QCOMPARE(sessions.activeBackend(), backendOne);

        // Each Backend's preferences request must use its own server host
        // and authentication, without any ambient global HTTP identity.
        // The shared synchronizer loads flags and sidebar preferences together.
        QTRY_COMPARE(serverOne.preferencesRequests, 1);
        QTRY_COMPARE(serverTwo.preferencesRequests, 1);
        QTRY_VERIFY(backendOne->preferences().loaded() && backendTwo->preferences().loaded());
        QCOMPARE(serverOne.identityRequests, 1);
        QCOMPARE(serverTwo.identityRequests, 1);
        checkCookies(serverOne.identityCookies, "token-one", "token-two");
        checkCookies(serverTwo.identityCookies, "token-two", "token-one");
        checkCookies(serverOne.preferenceCookies, "token-one", "token-two");
        checkCookies(serverTwo.preferenceCookies, "token-two", "token-one");

        backendOne->retrieveUserPreferences();
        backendTwo->retrieveUserPreferences();
        QTRY_COMPARE(serverOne.preferencesRequests, 2);
        QTRY_COMPARE(serverTwo.preferencesRequests, 2);
        checkCookies(serverOne.preferenceCookies, "token-one", "token-two");
        checkCookies(serverTwo.preferenceCookies, "token-two", "token-one");

        // Both accounts perform normal Backend API operations. They must
        // retrieve different server-local profiles, not just use different headers.
        serverOne.heldProfileId = "shared-profile-id";
        QString firstProfile;
        QString secondProfile;
        backendOne->retrieveUser(QStringLiteral("shared-profile-id"),
                                [&](const BackendUser& user) {
            firstProfile = user.id;
        });
        backendTwo->retrieveUser(QStringLiteral("shared-profile-id"),
                                [&](const BackendUser& user) {
            secondProfile = user.id;
        });
        QTRY_COMPARE(serverOne.heldProfiles.size(), 1);
        QTRY_COMPARE(secondProfile, QStringLiteral("user-two-profile"));
        QVERIFY(firstProfile.isEmpty());
        QVERIFY(backendTwo->getStorage().getUserById(secondProfile));
        QVERIFY(!backendOne->getStorage().getUserById(secondProfile));

        serverOne.releaseProfiles();
        QTRY_COMPARE(firstProfile, QStringLiteral("user-one-profile"));
        QVERIFY(backendOne->getStorage().getUserById(firstProfile));
        QVERIFY(!backendTwo->getStorage().getUserById(firstProfile));
        QVERIFY(!backendOne->getStorage().getUserById(secondProfile));
        QCOMPARE(secondProfile, QStringLiteral("user-two-profile"));
        QCOMPARE(serverOne.profileRequests, 1);
        QCOMPARE(serverTwo.profileRequests, 1);
        checkCookies(serverOne.profileCookies, "token-one", "token-two");
        checkCookies(serverTwo.profileCookies, "token-two", "token-one");

        // AttachmentService uses the Backend's HTTP transport (one manager,
        // queue and disk-cache partition per account). The other service
        // retains an error-local connector for expected 404 misses.
        QByteArray firstFile;
        QByteArray secondFile;
        accountOne->attachments().retrieveFile(
            QStringLiteral("shared-file"),
            [&](const QByteArray& data) { firstFile = data; });
        accountTwo->attachments().retrieveFile(
            QStringLiteral("shared-file"),
            [&](const QByteArray& data) { secondFile = data; });
        QTRY_COMPARE(firstFile, QByteArrayLiteral("bytes-user-one"));
        QTRY_COMPARE(secondFile, QByteArrayLiteral("bytes-user-two"));
        QCOMPARE(serverOne.fileRequests, 1);
        QCOMPARE(serverTwo.fileRequests, 1);
        checkCookies(serverOne.fileCookies, "token-one", "token-two");
        checkCookies(serverTwo.fileCookies, "token-two", "token-one");

        QTemporaryDir output;
        QVERIFY(output.isValid());
        for (int iteration = 0; iteration < 2; ++iteration) {
            const QString firstPath = output.filePath(
                QStringLiteral("first-%1.bin").arg(iteration));
            const QString secondPath = output.filePath(
                QStringLiteral("second-%1.bin").arg(iteration));
            bool firstSaved = false;
            bool secondSaved = false;
            QString firstError;
            QString secondError;
            QVERIFY(accountOne->attachments().downloadToFile(
                QStringLiteral("shared-file"), firstPath, {},
                [&](const QString& error) {
                    firstError = error;
                    firstSaved = true;
                }));
            QVERIFY(accountTwo->attachments().downloadToFile(
                QStringLiteral("shared-file"), secondPath, {},
                [&](const QString& error) {
                    secondError = error;
                    secondSaved = true;
                }));
            QTRY_VERIFY(firstSaved && secondSaved);
            QVERIFY2(firstError.isEmpty(), qPrintable(firstError));
            QVERIFY2(secondError.isEmpty(), qPrintable(secondError));
            QFile firstSavedFile(firstPath);
            QFile secondSavedFile(secondPath);
            QVERIFY(firstSavedFile.open(QIODevice::ReadOnly));
            QVERIFY(secondSavedFile.open(QIODevice::ReadOnly));
            QCOMPARE(firstSavedFile.readAll(), QByteArrayLiteral("bytes-user-one"));
            QCOMPARE(secondSavedFile.readAll(), QByteArrayLiteral("bytes-user-two"));
        }
        QCOMPARE(serverOne.fileRequests, 3);
        QCOMPARE(serverTwo.fileRequests, 3);
        checkCookies(serverOne.fileCookies, "token-one", "token-two");
        checkCookies(serverTwo.fileCookies, "token-two", "token-one");
        for (const QByteArray& cookie : serverOne.fileCookies)
            QVERIFY(!cookie.contains("STREAMONLY"));
        for (const QByteArray& cookie : serverTwo.fileCookies)
            QVERIFY(!cookie.contains("STREAMONLY"));

        // Account-owned attachment HTTP caches must never mix equal IDs
        // across origins.
        // A distinct path avoids prewarming this check in the earlier downloads.
        QByteArray firstLegacyFile;
        QByteArray secondLegacyFile;
        accountOne->attachments().retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { firstLegacyFile = data; });
        accountTwo->attachments().retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { secondLegacyFile = data; });
        QTRY_COMPARE(firstLegacyFile, QByteArrayLiteral("bytes-user-one"));
        QTRY_COMPARE(secondLegacyFile, QByteArrayLiteral("bytes-user-two"));
        QCOMPARE(serverOne.fileRequests, 4);
        QCOMPARE(serverTwo.fileRequests, 4);

        // A second read should use each account's own cached content rather
        // than a shared last-writer entry or another network fetch.
        QByteArray firstCachedFile;
        QByteArray secondCachedFile;
        accountOne->attachments().retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { firstCachedFile = data; });
        accountTwo->attachments().retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { secondCachedFile = data; });
        QTRY_COMPARE(firstCachedFile, QByteArrayLiteral("bytes-user-one"));
        QTRY_COMPARE(secondCachedFile, QByteArrayLiteral("bytes-user-two"));
        QCOMPARE(serverOne.fileRequests, 4);
        QCOMPARE(serverTwo.fileRequests, 4);

        QString firstChannel;
        QString secondChannel;
        ChannelReferenceService::instance(*backendOne).resolve(
            QStringLiteral("shared-team"), QStringLiteral("shared-channel"),
            [&](const QString& name) { firstChannel = name; });
        ChannelReferenceService::instance(*backendTwo).resolve(
            QStringLiteral("shared-team"), QStringLiteral("shared-channel"),
            [&](const QString& name) { secondChannel = name; });
        QTRY_COMPARE(firstChannel, QStringLiteral("user-one Channel"));
        QTRY_COMPARE(secondChannel, QStringLiteral("user-two Channel"));
        QCOMPARE(serverOne.referenceRequests, 1);
        QCOMPARE(serverTwo.referenceRequests, 1);
        checkCookies(serverOne.referenceCookies, "token-one", "token-two");
        checkCookies(serverTwo.referenceCookies, "token-two", "token-one");

        // The canonical SiteURL used for native forwarding is independent
        // of the most recently authenticated server's connection origin.
        // Login/startup may independently fetch the client configuration.
        // Count only the additional requests caused by permalink resolution.
        const int firstConfigBaseline = serverOne.clientConfigRequests;
        const int secondConfigBaseline = serverTwo.clientConfigRequests;
        QString firstPermalink;
        QString secondPermalink;
        QString firstLinkError;
        QString secondLinkError;
        PostPermalinkService::instance(*backendOne).resolve(
            QStringLiteral("abcdefghijklmnopqrstuvwxyz"), QStringLiteral("shared-team"), true,
            [&](const QString& url, const QString& error) {
                firstPermalink = url;
                firstLinkError = error;
            });
        PostPermalinkService::instance(*backendTwo).resolve(
            QStringLiteral("abcdefghijklmnopqrstuvwxyz"), QStringLiteral("shared-team"), true,
            [&](const QString& url, const QString& error) {
                secondPermalink = url;
                secondLinkError = error;
            });
        QTRY_VERIFY(!firstPermalink.isEmpty() && !secondPermalink.isEmpty());
        QVERIFY(firstLinkError.isEmpty());
        QVERIFY(secondLinkError.isEmpty());
        QVERIFY(firstPermalink.startsWith(
            QStringLiteral("https://canonical-user-one.example.test/")));
        QVERIFY(secondPermalink.startsWith(
            QStringLiteral("https://canonical-user-two.example.test/")));
        QCOMPARE(serverOne.clientConfigRequests, firstConfigBaseline + 1);
        QCOMPARE(serverTwo.clientConfigRequests, secondConfigBaseline + 1);
        checkCookies(serverOne.clientConfigCookies, "token-one", "token-two");
        checkCookies(serverTwo.clientConfigCookies, "token-two", "token-one");

        // Neither server has the post's channel or team in Storage. Cold
        // navigation must first fetch the post, channel, and team through
        // the owning Backend; equal post IDs must not cross account boundaries.
        QSignalSpy firstDestination(&accountOne->navigation(), &AppNavigationService::channelRequested);
        QSignalSpy secondDestination(&accountTwo->navigation(), &AppNavigationService::channelRequested);
        accountOne->navigation().openPost(QStringLiteral("abcdefghijklmnopqrstuvwxyz"));
        accountTwo->navigation().openPost(QStringLiteral("abcdefghijklmnopqrstuvwxyz"));
        QTRY_VERIFY(backendOne->getStorage().getChannelById(
            QStringLiteral("channel-user-one")) != nullptr);
        QTRY_VERIFY(backendTwo->getStorage().getChannelById(
            QStringLiteral("channel-user-two")) != nullptr);
        QVERIFY(!backendOne->getStorage().getChannelById(
            QStringLiteral("channel-user-two")));
        QVERIFY(!backendTwo->getStorage().getChannelById(
            QStringLiteral("channel-user-one")));
        // Cold navigation first resolves the missing post; the forced
        // around-post context subsequently validates that same post via
        // PostRepository::loadPost(). Both reads must stay on the owner.
        QTRY_COMPARE(serverOne.postLookupRequests, 2);
        QTRY_COMPARE(serverTwo.postLookupRequests, 2);
        QTRY_COMPARE(serverOne.channelLookupRequests, 1);
        QTRY_COMPARE(serverTwo.channelLookupRequests, 1);
        QTRY_COMPARE(serverOne.channelMembershipRequests, 1);
        QTRY_COMPARE(serverTwo.channelMembershipRequests, 1);
        checkCookies(serverOne.channelMembershipCookies, "token-one", "token-two");
        checkCookies(serverTwo.channelMembershipCookies, "token-two", "token-one");
        QTRY_COMPARE(serverOne.contextPageRequests, 2);
        QTRY_COMPARE(serverTwo.contextPageRequests, 2);
        QTRY_COMPARE(serverOne.teamLookupRequests, 1);
        QTRY_COMPARE(serverTwo.teamLookupRequests, 1);
        QTRY_COMPARE(firstDestination.size(), 1);
        QTRY_COMPARE(secondDestination.size(), 1);
        QCOMPARE(firstDestination.first().at(0).toString(), QStringLiteral("channel-user-one"));
        QCOMPARE(secondDestination.first().at(0).toString(), QStringLiteral("channel-user-two"));
        QCOMPARE(firstDestination.first().at(1).toString(), QStringLiteral("abcdefghijklmnopqrstuvwxyz"));
        QCOMPARE(secondDestination.first().at(1).toString(), QStringLiteral("abcdefghijklmnopqrstuvwxyz"));
        checkCookies(serverOne.postLookupCookies, "token-one", "token-two");
        checkCookies(serverTwo.postLookupCookies, "token-two", "token-one");
        checkCookies(serverOne.channelLookupCookies, "token-one", "token-two");
        checkCookies(serverTwo.channelLookupCookies, "token-two", "token-one");
        checkCookies(serverOne.contextPageCookies, "token-one", "token-two");
        checkCookies(serverTwo.contextPageCookies, "token-two", "token-one");
        checkCookies(serverOne.teamLookupCookies, "token-one", "token-two");
        checkCookies(serverTwo.teamLookupCookies, "token-two", "token-one");

        // Resetting one Backend must leave the other account able to make
        // fresh, authenticated requests. Do not assert a preferences count:
        // other services can independently refresh preferences in the background.
        QPointer<Backend> firstGuard = backendOne;
        QSignalSpy retirement(&sessions, &AccountManager::sessionRetirementRequested);
        // Auth expiry is handled even with no MainWindow attached.
        emit backendOne->authenticationExpired();
        QCOMPARE(retirement.count(), 1);
        QVERIFY(sessions.isRetiring(backendOne));
        QVERIFY(!backendOne->loggedIn());
        QCOMPARE(accountOne->backend(), backendOne);
        QVERIFY(backendOne->getStorage().loginUser);
        QVERIFY(!sessions.requestLogout(*backendOne, true));
        // A signal observer is not a presentation participant. The manager
        // must finish expiry without any external acknowledgement.
        QTRY_VERIFY(!accountOne->backend());
        QVERIFY(!sessions.hasRetiringSessions());
        QTRY_VERIFY(firstGuard.isNull());
        sessions.onNetworkChanged();
        QCOMPARE(accountOne->state(), AccountConnectionState::AuthenticationRequired);
        QVERIFY(!accountOne->loginInProgress());
        QVERIFY(backendTwo->loggedIn());
        // Session-ending invalidates only this registration. The second
        // account stays selected and retains all its Storage and transports.
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QCOMPARE(sessions.registeredBackends().first(), backendTwo);
        QVERIFY(sessions.activeBackend() == nullptr); // Offline selection remains.
        QVERIFY(!sessions.findAccount(serverOne.origin(), QStringLiteral("user-one")));
        QCOMPARE(sessions.findAccount(serverTwo.origin(), QStringLiteral("user-two")),
                 backendTwo);
        QVERIFY(!accountOne->backend());
        QString profileAfterOtherReset;
        backendTwo->retrieveUser(QStringLiteral("after-other-backend-reset"),
                                [&](const BackendUser& user) {
            profileAfterOtherReset = user.id;
        });
        QTRY_COMPARE(profileAfterOtherReset, QStringLiteral("user-two-profile"));
        checkCookies(serverTwo.profileCookies, "token-two", "token-one");
    }

    void retainedPostLeaseDoesNotAffectReplacementWithSameId()
    {
        AccountManager manager;
        auto* account = manager.createAccount();
        QVERIFY(account);
        auto& storage = *account->storage();
        // Group-channel display names are normalized against the login user.
        QVERIFY(storage.addUser(QJsonObject{{"id", "lease-user"}, {"username", "tester"}}, true));
        auto& repository = account->posts();
        const QJsonObject channelJson{{"id", "lease-channel"}, {"type", "G"}};
        auto* channel = storage.addGroupChannel(channelJson);
        QVERIFY(channel);
        const QJsonObject raw{{"id", "lease-post"}, {"channel_id", "lease-channel"},
            {"message", "Old body"}, {"create_at", 1000}};
        auto* old = channel->addPost(raw);
        QVERIFY(old);
        auto oldLease = repository.leasePost(*old);
        QVERIFY(oldLease);
        QVERIFY(repository.isPostLeased(channel->id, old->id));
        QVERIFY(!channel->evictPostBody(old->id));
        std::weak_ptr<const BackendPost> oldWeak = old->weak_from_this();
        storage.eraseChannel(*channel);
        QCOMPARE(oldLease.get(), static_cast<const BackendPost*>(old));
        QCOMPARE(old->message, QStringLiteral("Old body"));

        channel = storage.addGroupChannel(channelJson);
        QVERIFY(channel);
        auto changed = raw;
        changed.insert(QStringLiteral("message"), QStringLiteral("New body"));
        auto* replacement = channel->addPost(changed);
        QVERIFY(replacement && replacement != old);
        auto first = repository.leasePost(*replacement);
        auto second = repository.leasePost(*replacement);
        QVERIFY(first && second);
        oldLease.reset();
        QVERIFY(oldWeak.expired());
        QVERIFY(repository.isPostLeased(channel->id, replacement->id));
        first.reset();
        QVERIFY(repository.isPostLeased(channel->id, replacement->id));
        QVERIFY(!channel->evictPostBody(replacement->id));
        second.reset();
        QVERIFY(!repository.isPostLeased(channel->id, replacement->id));
        QCOMPARE(replacement->message, QStringLiteral("New body"));
        QVERIFY(channel->evictPostBody(replacement->id));
    }

    void eventGapRefreshesCatalogWithoutReplacingSession()
    {
        FakeMattermostServer server(QByteArrayLiteral("gap-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        // Exercise explicit catalog recovery while the realtime stream is
        // healthy. Other tests cover the deliberate 404/unavailable fixture.
        QWebSocketServer stream(QStringLiteral("catalog-recovery-test"), QWebSocketServer::NonSecureMode);
        QVERIFY(stream.listen(QHostAddress::LocalHost));
        server.webSocketUrl = QStringLiteral("ws://127.0.0.1:%1").arg(stream.serverPort());
        connect(&stream, &QWebSocketServer::newConnection, &stream, [&stream] {
            while (stream.hasPendingConnections()) {
                auto* peer = stream.nextPendingConnection();
                peer->setParent(&stream);
                connect(peer, &QWebSocket::disconnected, peer, &QObject::deleteLater);
                connect(peer, &QWebSocket::textMessageReceived, peer, [peer](const QString& message) {
                    const auto request = QJsonDocument::fromJson(message.toUtf8()).object();
                    if (request.contains(QStringLiteral("seq")))
                        peer->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
                            {QStringLiteral("seq_reply"), request.value(QStringLiteral("seq"))},
                            {QStringLiteral("status"), QStringLiteral("OK")}
                        }).toJson(QJsonDocument::Compact)));
                });
                peer->sendTextMessage(QStringLiteral(R"({"event":"hello","seq":0,"data":{"connection_id":"catalog-stream"}})"));
            }
        });
        QJsonObject team{{"id", "gap-team"}, {"name", "gap"}, {"display_name", "Before"}};
        QJsonObject channel{{"id", "gap-channel"}, {"team_id", "gap-team"},
                            {"type", "O"}, {"name", "gap"}, {"display_name", "Before"}};
        server.ownTeams = QJsonArray{team};
        server.ownChannels = QJsonArray{channel};
        AccountManager manager;
        auto* account = manager.createAccount();
        bool ready = false;
        account->login(credentials(server, QStringLiteral("gap-token")), {},
                       [&](bool success, const QString&) { ready = success; },
                       Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        auto* session = account->backend();
        QVERIFY(session);
        QTRY_VERIFY(session->accountCatalogReady());
        QTRY_VERIFY(session->webSocketConnectionState() == WebSocketConnector::ConnectionState::Connected);
        QPointer<BackendTeam> oldTeam(account->storage()->getTeamById(QStringLiteral("gap-team")));
        QPointer<BackendChannel> oldChannel(account->storage()->getChannelById(QStringLiteral("gap-channel")));
        QVERIFY(oldTeam && oldChannel);
        server.cachedPost = QJsonObject{{"id", "cached-post"}, {"channel_id", "gap-channel"},
            {"user_id", "gap-user"}, {"message", "Before"}, {"create_at", 1000}, {"update_at", 1000}};
        auto* post = oldChannel->addPost(server.cachedPost);
        QVERIFY(post);
        auto lease = account->posts().leasePost(*post);
        server.cachedPost.insert(QStringLiteral("message"), QStringLiteral("Edited"));
        server.cachedPost.insert(QStringLiteral("update_at"), 2000);
        server.cachedPost.insert(QStringLiteral("edit_at"), 2000);
        team.insert(QStringLiteral("display_name"), QStringLiteral("After"));
        channel.insert(QStringLiteral("display_name"), QStringLiteral("After"));
        server.ownTeams = QJsonArray{team};
        server.ownChannels = QJsonArray{channel};
        QSignalSpy recovered(session, &Backend::realtimeGapCatalogRecovered);
        // An invalid channel must not be mistaken for authoritative removal.
        const int requestsBefore = server.ownChannelRequests;
        server.ownChannels = QJsonArray{QJsonObject{{"type", "O"}}};
        session->reconcileAfterEventGap();
        QTRY_VERIFY(server.ownChannelRequests > requestsBefore);
        QCOMPARE(recovered.size(), 0);
        QCOMPARE(account->storage()->getChannelById(QStringLiteral("gap-channel")), oldChannel.data());
        server.ownChannels = QJsonArray{channel};
        QTRY_COMPARE(recovered.size(), 1);
        QCOMPARE(account->backend(), session);
        QCOMPARE(account->storage()->getTeamById(QStringLiteral("gap-team")), oldTeam.data());
        QCOMPARE(account->storage()->getChannelById(QStringLiteral("gap-channel")), oldChannel.data());
        QCOMPARE(oldChannel->display_name, QStringLiteral("After"));
        QTRY_COMPARE(post->message, QStringLiteral("Edited"));
        QCOMPARE(oldChannel->postIdToPost.value(post->id), post);
        // A cold resident is not fetched by recovery. Its next consumer
        // validates it lazily, including deletion missed while disconnected.
        lease = {};
        server.cachedPostMissing = true;
        session->reconcileAfterEventGap();
        QTRY_COMPARE(recovered.size(), 2);
        QVERIFY(session->webSocketConnectionState() == WebSocketConnector::ConnectionState::Connected);
        QVERIFY(!post->isDeleted);
        lease = account->posts().leasePost(*post);
        QTRY_VERIFY(post->isDeleted);
        QCOMPARE(account->backend(), session);

        // A headless frontend can open history and send via the very same
        // account services. The real REST acknowledgement and subsequent
        // realtime echo must retain exactly one canonical post.
        account->posts().recordChannelOpened(oldChannel->id);
        const QString createdId = QStringLiteral("created-post");
        server.createdPostResponse = QJsonObject{
            {"id", createdId}, {"channel_id", oldChannel->id},
            {"user_id", session->getLoginUser().id}, {"root_id", ""},
            {"message", "Headless send"}, {"create_at", 3000}, {"update_at", 3000}};
        int accepted = 0;
        int incoming = 0;
        connect(session, &Backend::localPostAccepted, this,
                [&](BackendChannel&, const BackendPost&) { ++accepted; });
        connect(session, &Backend::onNewPost, this,
                [&](BackendChannel&, const BackendPost&) { ++incoming; });
        session->postCreator().createPostDetailed(
            *oldChannel, QStringLiteral("Headless send"), {}, {}, {}, {}, {});
        QTRY_COMPARE(server.postCreates.size(), 1);
        QCOMPARE(server.postCreates.first().value("message").toString(), QStringLiteral("Headless send"));
        QTRY_COMPARE(accepted, 1);
        auto* created = oldChannel->postIdToPost.value(createdId, nullptr);
        QVERIFY(created);
        const QJsonObject broadcast{{"channel_id", oldChannel->id}};
        const auto data = [](const QJsonObject& json) {
            return QJsonObject{{"post", QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact))}};
        };
        WebSocketEventHandler handler(*session);
        handler.handleEvent(PostEvent(data(server.createdPostResponse), broadcast));
        QCOMPARE(incoming, 0);
        QCOMPARE(oldChannel->postIdToPost.value(createdId, nullptr), created);
        QJsonObject received = server.createdPostResponse;
        received.insert("id", "incoming-post");
        received.insert("user_id", "remote-peer");
        received.insert("message", "Headless receive");
        received.insert("create_at", 4000);
        received.insert("update_at", 4000);
        handler.handleEvent(PostEvent(data(received), broadcast));
        QCOMPARE(incoming, 1);
        QVERIFY(oldChannel->postIdToPost.contains(QStringLiteral("incoming-post")));

        // A terminal continuity failure must release the session even in a
        // runtime that has never registered a presentation participant.
        QPointer<Backend> failedSession(session);
        emit session->realtimeRecoveryFailed();
        QVERIFY(manager.hasRetiringSessions());
        QTRY_VERIFY(failedSession.isNull());
        QVERIFY(!manager.hasRetiringSessions());
        QVERIFY(oldChannel);
        QCOMPARE(account->storage()->getChannelById(QStringLiteral("gap-channel")), oldChannel.data());
    }

    void explicitDisconnectSuspendsSessionWithoutLogoutOrAutoReconnect()
    {
        FakeMattermostServer server(QByteArrayLiteral("manual-disconnect"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager sessions;
        auto* account = sessions.createAccount();
        bool ready = false;
        account->login(credentials(server, QStringLiteral("manual-token")), QStringLiteral("Office"),
                       [&](bool ok, const QString&) { ready = ok; },
                       Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(ready);
        auto* backend = account->backend();
        QVERIFY(backend);
        QCOMPARE(sessions.registeredBackends().size(), 1);
        auto* storage = account->storage();
        QCOMPARE(storage, &backend->getStorage());
        QVERIFY(storage->loginUser);
        const QString userId = storage->loginUser->id;
        const QString endpoint = storage->serverEndpoint();
        QPointer<BackendUser> cachedUser(storage->loginUser);
        const QString teamId = QStringLiteral("offline-team");
        const QString channelId = QStringLiteral("offline-channel");
        const QString postId = QStringLiteral("offline-post");
        auto* team = storage->addTeam(QJsonObject{
            {QStringLiteral("id"), teamId},
        });
        QVERIFY(team);
        auto* channel = storage->addOwnChannel(QJsonObject{
            {QStringLiteral("id"), channelId},
            {QStringLiteral("team_id"), teamId},
            {QStringLiteral("type"), QStringLiteral("O")},
        });
        QVERIFY(channel);
        auto* post = channel->addPost(QJsonObject{
            {QStringLiteral("id"), postId},
            {QStringLiteral("channel_id"), channelId},
            {QStringLiteral("user_id"), userId},
            {QStringLiteral("message"), QStringLiteral("Cached offline")},
        });
        QVERIFY(post);
        QPointer<BackendChannel> cachedChannel(channel);
        QPointer<Backend> retiredBackend(backend);
        // Real Account routing: channel and thread receive independent
        // typing signals, even with no QWidget or Backend view registration.
        QObject timelineOwner;
        auto* channelSource = account->createPostSource(*channel, {}, timelineOwner)
                                  ->authoritativeSource();
        auto* threadSource = account->createPostSource(*channel, postId, timelineOwner)
                                 ->authoritativeSource();
        channelSource->setTypingRequested(true);
        threadSource->setTypingRequested(true);
        const auto peerId = QStringLiteral("typing-peer");
        backend->noteUserTyping(channelId, {}, peerId);
        QCOMPARE(channelSource->typingUsers(), (QStringList{peerId}));
        QVERIFY(threadSource->typingUsers().isEmpty());
        backend->noteUserTyping(channelId, postId, peerId);
        QCOMPARE(threadSource->typingUsers(), (QStringList{peerId}));
        backend->noteUserPosted(channelId, {}, peerId);
        QVERIFY(channelSource->typingUsers().isEmpty());
        QCOMPARE(threadSource->typingUsers(), (QStringList{peerId}));
        threadSource->setTypingRequested(false);
        backend->noteUserTyping(channelId, postId, peerId);
        QVERIFY(threadSource->typingUsers().isEmpty());
        backend->noteUserTyping(channelId, {}, userId);
        QVERIFY(channelSource->typingUsers().isEmpty());
        backend->noteUserTyping(channelId, {}, peerId);
        QSignalSpy suspended(&sessions, &AccountManager::sessionRetirementRequested);
        const int logoutBaseline = server.logoutRequests;
        QVERIFY(sessions.disconnectAccount(account->id()));
        QCOMPARE(suspended.count(), 1);
        QCOMPARE(account->state(), AccountConnectionState::Disconnected);
        QVERIFY(channelSource->typingUsers().isEmpty());
        QVERIFY(threadSource->typingUsers().isEmpty());
        QVERIFY(!sessions.disconnectAccount(account->id()));
        QCOMPARE(server.logoutRequests, logoutBaseline);
        // Deliver the queued autonomous completion without processing the
        // old Backend's DeferredDelete yet.
        QCoreApplication::sendPostedEvents(&sessions, QEvent::MetaCall);
        QVERIFY(!sessions.hasRetiringSessions());
        QCOMPARE(sessions.registeredBackends().size(), 0);
        QVERIFY(!account->backend());
        // Connect immediately creates a replacement. Disconnect cancels it
        // even while the old object still awaits deletion.
        const int requestsBeforeReconnect = server.identityRequests;
        sessions.restoreAccount(account->id());
        QVERIFY(!account->backend());
        QVERIFY(account->loginInProgress());
        QVERIFY(sessions.disconnectAccount(account->id()));
        QCoreApplication::sendPostedEvents(backend, QEvent::DeferredDelete);
        QVERIFY(retiredBackend.isNull());
        QCoreApplication::processEvents();
        QVERIFY(!account->backend());
        QCOMPARE(server.identityRequests, requestsBeforeReconnect);
        QCOMPARE(account->storage(), storage);
        QVERIFY(cachedUser);
        QCOMPARE(storage->getUserById(userId), cachedUser.data());
        QVERIFY(cachedChannel);
        QCOMPARE(storage->getChannelById(channelId), cachedChannel.data());
        QCOMPARE(cachedChannel->postIdToPost.value(postId), post);
        QCOMPARE(post->message, QStringLiteral("Cached offline"));
        QCOMPARE(post->author.data(), static_cast<const BackendUser*>(cachedUser.data()));
        QCOMPARE(storage->serverEndpoint(), endpoint);
        sessions.restoreActiveProfile();
        const int identityBaseline = server.identityRequests;
        sessions.onNetworkChanged();
        // A manual pause survives active-profile reconciliation and network
        // change hints, so no implicit login or WebSocket retry can undo it.
        QCOMPARE(server.identityRequests, identityBaseline);
        QCOMPARE(account->state(), AccountConnectionState::Disconnected);
        QVERIFY(!account->loginInProgress());
        QCOMPARE(server.logoutRequests, logoutBaseline);
    }

};

QTEST_GUILESS_MAIN(ApplicationStartupTest)
#include "ApplicationStartupTest.moc"
