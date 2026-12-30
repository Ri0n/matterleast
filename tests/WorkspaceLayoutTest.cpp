#include <QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

#include "workspaces/WorkspaceLayout.h"

using Mattermost::WorkspaceLayout;

namespace {
WorkspaceLayout sampleLayout()
{
    WorkspaceLayout layout;
    layout.accounts = {
        {QStringLiteral("s1"), QStringLiteral("Serv1")},
        {QStringLiteral("s2"), QStringLiteral("Serv2")},
        {QStringLiteral("s3"), QStringLiteral("Serv3")},
        {QStringLiteral("s4"), QStringLiteral("Serv4")},
        {QStringLiteral("s5"), QStringLiteral("Serv5")}};
    layout.profiles = {
        {QStringLiteral("sim"), QStringLiteral("Simultaneous"),
         {QStringLiteral("s1"), QStringLiteral("s2"), QStringLiteral("s3")}},
        {QStringLiteral("solo4"), QStringLiteral("Serv4"), {QStringLiteral("s4")}},
        {QStringLiteral("solo5"), QStringLiteral("Serv5"), {QStringLiteral("s5")}}};
    layout.views = {
        {QStringLiteral("merged"), QStringLiteral("sim"),
         QStringLiteral("Merged"), {QStringLiteral("s1"), QStringLiteral("s2")}},
        {QStringLiteral("s3view"), QStringLiteral("sim"),
         QStringLiteral("Serv3"), {QStringLiteral("s3")}},
        {QStringLiteral("s4view"), QStringLiteral("solo4"),
         QStringLiteral("Serv4"), {QStringLiteral("s4")}},
        {QStringLiteral("s5view"), QStringLiteral("solo5"),
         QStringLiteral("Serv5"), {QStringLiteral("s5")}}};
    layout.activeViewId = QStringLiteral("merged");
    return layout;
}
} // namespace

class WorkspaceLayoutTest : public QObject
{
    Q_OBJECT

private slots:
    void ambiguousLegacyTokenStaysDisabledAfterRemovingOneOwner()
    {
        WorkspaceLayout layout;
        const auto first = layout.upsertAuthenticatedAccount("https://host/App", "a", "login", "One");
        const auto second = layout.upsertAuthenticatedAccount("https://host/app", "b", "login", "Two");
        const auto third = layout.upsertAuthenticatedAccount("https://host/app", "c", "other", "Three");
        const auto old = layout.toJson().replace(",\"sessionGeneration\":1", "");
        QVERIFY(!old.contains("sessionGeneration"));
        auto restored = WorkspaceLayout::fromJson(old);
        QVERIFY(restored && restored->accounts.size() == 3);
        QVERIFY(restored->account(first)->tokenGeneration);
        QVERIFY(restored->account(second)->tokenGeneration);
        QCOMPARE(restored->account(third)->tokenGeneration, 0u);
        QVERIFY(restored->removeAccount(first));
        restored = WorkspaceLayout::fromJson(restored->toJson());
        QVERIFY(restored && restored->account(second)->tokenGeneration);
        QVERIFY(restored->configureAccount(third, "https://elsewhere", "other", "Three", {}));
        QVERIFY(restored->account(third)->tokenGeneration);
    }

    void serverMirrors()
    {
        auto layout = sampleLayout();
        const auto mirrors = WorkspaceLayout::parseMirrors(QStringLiteral(
            " https://mirror.invalid:443/mm/ \n\nhttps://mirror.invalid/mm\nhttp://other.invalid/"));
        QVERIFY(mirrors);
        QCOMPARE(mirrors->size(), 2);
        layout.accounts.first().mirrors = *mirrors;
        const auto restored = WorkspaceLayout::fromJson(layout.toJson());
        QVERIFY(restored);
        QCOMPARE(restored->accounts.first().mirrors, *mirrors);
        QVERIFY(restored->accounts.last().mirrors.isEmpty());
        for (const char* invalid : {"file:///path", "https://user@mirror.invalid",
                                    "https://mirror.invalid?q", "https://mirror.invalid#part"})
            QVERIFY(!WorkspaceLayout::parseMirrors(QString::fromLatin1(invalid)));
    }

    void stagedTopologyEditing()
    {
        const auto original = sampleLayout();
        auto draft = original;
        QVERIFY(draft.setProfileMember("sim", "s2", false));
        QCOMPARE(draft.views[0].accountIds, QStringList({"s1"}));
        QCOMPARE(original.views[0].accountIds.size(), 2);
        QVERIFY(!draft.setViewMember("merged", "s2", true));
        QVERIFY(draft.setProfileMember("sim", "s2", true));
        QVERIFY(draft.setViewMember("merged", "s2", true));
        QVERIFY(draft.moveViewMember("merged", "s2", -1));
        QCOMPARE(draft.views[0].accountIds, QStringList({"s2", "s1"}));
        const auto profile = draft.addProfile("Other", "s1");
        QVERIFY(!profile.isEmpty());
        const auto view = draft.addView(profile, "Another");
        QVERIFY(!view.isEmpty());
        QVERIFY(draft.moveProfile(profile, -1));
        QVERIFY(draft.moveView(view, -1));
        QVERIFY(draft.validateEdit());
        QVERIFY(draft.selectView(view));
        QVERIFY(draft.removeView(view));
        QVERIFY(draft.activeViewId != view);
        QVERIFY(draft.removeProfile(profile));
        QVERIFY(draft.validateEdit());
        QVERIFY(draft.setProfileMember("sim", "s3", false));
        QVERIFY(!draft.validateEdit());
        QVERIFY(draft.setViewMember("s3view", "s1", true));
        QVERIFY(draft.validateEdit());
    }

    void savedSearchesRoundTripAndIsolation()
    {
        auto layout = sampleLayout();
        QVERIFY(layout.saveSearch("s1", "team", "  from:user  ", "My posts"));
        QVERIFY(layout.saveSearch("s1", {}, "from:user", "All teams"));
        QVERIFY(layout.saveSearch("s2", "team", "from:user", "Other account"));
        QVERIFY(!layout.saveSearch("s1", "team", "from:user", "My posts"));
        const auto id = layout.account("s1")->savedSearches.first().id;
        QVERIFY(layout.saveSearch("s1", "team", "from:user", "Renamed"));
        QCOMPARE(layout.account("s1")->savedSearches.first().id, id);
        const auto restored = WorkspaceLayout::fromJson(layout.toJson());
        QVERIFY(restored);
        QCOMPARE(restored->account("s1")->savedSearches.size(), 2);
        QCOMPARE(restored->account("s1")->savedSearches.first().name, QStringLiteral("Renamed"));
        QCOMPARE(restored->account("s1")->savedSearches.first().terms, QStringLiteral("from:user"));
        QCOMPARE(restored->account("s1")->savedSearches.first().teamId, QStringLiteral("team"));
        // The same query/scope intentionally has the same server key in
        // separate accounts. Removing it must affect only its owning account.
        QCOMPARE(layout.account("s2")->savedSearches.first().id, id);
        QVERIFY(layout.removeSavedSearch("s2", id));
        QVERIFY(layout.account("s2")->savedSearches.isEmpty());
        QCOMPARE(layout.account("s1")->savedSearches.size(), 2);
        QCOMPARE(layout.account("s1")->savedSearches.first().name, QStringLiteral("Renamed"));
        QVERIFY(!layout.removeSavedSearch("s2", id));
        QVERIFY(layout.removeSavedSearch("s1", id));
        QCOMPARE(layout.account("s1")->savedSearches.size(), 1);
    }

    void serverBookmarkSnapshotsAndPendingWrites()
    {
        auto layout = sampleLayout();
        layout.accounts[0].serverBaseUrl = QStringLiteral("https://one.example.invalid");
        layout.accounts[0].serverUserId = QStringLiteral("user-a");
        layout.accounts[0].loginName = QStringLiteral("user-a");
        QVERIFY(layout.saveSearch("s1", {}, "from:user-a", "Local"));
        const auto id = layout.account("s1")->savedSearches.first().id;
        QCOMPARE(id.size(), 32);
        const auto original = layout.account("s1")->pendingSavedSearches.value(id);
        QVERIFY(original.isString());

        auto otherDevice = sampleLayout();
        QVERIFY(otherDevice.saveSearch("s1", {}, "from:user-a", "Remote"));
        QCOMPARE(otherDevice.account("s1")->savedSearches.first().id, id);
        const auto remote = otherDevice.account("s1")->pendingSavedSearches.value(id);
        const QJsonObject preference{
            {"user_id", "user-a"}, {"category", WorkspaceLayout::savedSearchCategory()},
            {"name", id}, {"value", remote}
        };

        // A snapshot cannot erase an unacknowledged local edit.
        QVERIFY(!layout.applySavedSearchPreferences("s1", {preference}, true));
        QCOMPARE(layout.account("s1")->savedSearches.first().name, QStringLiteral("Local"));
        QVERIFY(layout.saveSearch("s1", {}, "from:user-a", "Newer"));
        QVERIFY(!layout.acknowledgeSavedSearch("s1", id, original));
        const auto latest = layout.account("s1")->pendingSavedSearches.value(id);
        QVERIFY(layout.acknowledgeSavedSearch("s1", id, latest));
        QVERIFY(layout.applySavedSearchPreferences("s1", {preference}, false));
        QCOMPARE(layout.account("s1")->savedSearches.first().name, QStringLiteral("Remote"));

        // Foreign-user updates/deletions and unrelated categories cannot
        // change an existing bookmark.
        auto foreign = preference;
        foreign.insert("user_id", "user-b");
        QVERIFY(!layout.applySavedSearchPreferences("s1", {foreign}, false, true));
        auto unrelated = preference;
        unrelated.insert("category", "flagged_post");
        QVERIFY(!layout.applySavedSearchPreferences("s1", {unrelated}, false, true));

        QVERIFY(layout.removeSavedSearch("s1", id));
        const auto restored = WorkspaceLayout::fromJson(layout.toJson());
        QVERIFY(restored);
        layout = *restored;
        QVERIFY(layout.account("s1")->pendingSavedSearches.contains(id));
        QVERIFY(layout.account("s1")->pendingSavedSearches.value(id).isNull());
        QVERIFY(!layout.applySavedSearchPreferences("s1", {preference}, true));
        QVERIFY(layout.account("s1")->savedSearches.isEmpty());
        QVERIFY(layout.acknowledgeSavedSearch("s1", id, QJsonValue(QJsonValue::Null)));
        QVERIFY(layout.applySavedSearchPreferences("s1", {preference}, true));
        QVERIFY(layout.applySavedSearchPreferences("s1", {preference}, false, true));
        QVERIFY(layout.account("s1")->savedSearches.isEmpty());
        QVERIFY(layout.account("s2")->savedSearches.isEmpty());
    }

    void localOnlyBookmarksAreNotMigrated()
    {
        const auto layout = sampleLayout();
        auto root = QJsonDocument::fromJson(layout.toJson()).object();
        auto accounts = root.value("accounts").toArray();
        auto account = accounts.first().toObject();
        account.insert("savedSearches", QJsonArray{QJsonObject{
            {"id", "legacy-id"}, {"name", "Old"}, {"terms", "word"}, {"teamId", ""}
        }});
        accounts[0] = account;
        root.insert("accounts", accounts);
        const auto restored = WorkspaceLayout::fromJson(QJsonDocument(root).toJson());
        QVERIFY(restored);
        QVERIFY(restored->account("s1")->savedSearches.isEmpty());
        QVERIFY(restored->account("s1")->pendingSavedSearches.isEmpty());
    }

    void uniqueServerAccountAndActiveProfile()
    {
        auto layout = sampleLayout();
        layout.accounts[0].serverBaseUrl = QStringLiteral("https://example.org:443/chat");
        layout.accounts[0].serverUserId = QStringLiteral("user1");
        layout.accounts[0].loginName = QStringLiteral("alice");
        layout.accounts[1].serverBaseUrl = QStringLiteral("https://example.org/other");
        layout.accounts[1].serverUserId = QStringLiteral("user2");
        layout.accounts[1].loginName = QStringLiteral("bob");
        const auto* account = layout.uniqueAccountForServer(QStringLiteral("https://example.org/chat/"));
        QVERIFY(account);
        QCOMPARE(account->id, QStringLiteral("s1"));
        QVERIFY(layout.activeProfileAccountIds().contains(account->id));
        QVERIFY(layout.selectView(QStringLiteral("s4view")));
        QVERIFY(!layout.activeProfileAccountIds().contains(account->id));
        // Even an account outside the active profile makes delivery ambiguous.
        layout.accounts[1].serverBaseUrl = QStringLiteral("https://example.org/chat/");
        QVERIFY(!layout.uniqueAccountForServer(QStringLiteral("https://example.org/chat")));
        QVERIFY(!layout.uniqueAccountForServer(QStringLiteral("https://example.org/")));
    }

    void viewSwitchKeepsAllProfileAccountsConnected()
    {
        WorkspaceLayout layout = sampleLayout();
        QVERIFY(layout.validate());
        const auto transition = layout.transitionTo(QStringLiteral("s3view"));
        QVERIFY(transition.has_value());
        QVERIFY(transition->disconnectAccountIds.isEmpty());
        QVERIFY(transition->connectAccountIds.isEmpty());
        QCOMPARE(transition->visibleAccountIds, QStringList({QStringLiteral("s3")}));
        QVERIFY(layout.selectView(QStringLiteral("s3view")));
        QCOMPARE(layout.activeViewId, QStringLiteral("s3view"));
    }

    void exclusiveProfileSwitchPlansDisconnectBeforeConnect()
    {
        WorkspaceLayout layout = sampleLayout();
        const auto transition = layout.transitionTo(QStringLiteral("s4view"));
        QVERIFY(transition.has_value());
        QCOMPARE(transition->disconnectAccountIds,
                 QStringList({QStringLiteral("s1"), QStringLiteral("s2"),
                              QStringLiteral("s3")}));
        QCOMPARE(transition->connectAccountIds,
                 QStringList({QStringLiteral("s4")}));
        QCOMPARE(transition->targetProfileId, QStringLiteral("solo4"));
        QVERIFY(layout.selectView(QStringLiteral("s4view")));
        const auto returnPlan = layout.transitionTo(QStringLiteral("merged"));
        QVERIFY(returnPlan.has_value());
        QCOMPARE(returnPlan->disconnectAccountIds, QStringList({QStringLiteral("s4")}));
        QCOMPARE(returnPlan->connectAccountIds,
                 QStringList({QStringLiteral("s1"), QStringLiteral("s2"),
                              QStringLiteral("s3")}));
    }

    void overlappingViewsShareConnections()
    {
        WorkspaceLayout layout = sampleLayout();
        layout.views.append({QStringLiteral("work"), QStringLiteral("sim"),
                             QStringLiteral("Work"),
                             {QStringLiteral("s2"), QStringLiteral("s3")}});
        QVERIFY(layout.validate());
        const auto transition = layout.transitionTo(QStringLiteral("work"));
        QVERIFY(transition.has_value());
        QVERIFY(transition->connectAccountIds.isEmpty());
        QVERIFY(transition->disconnectAccountIds.isEmpty());
        QCOMPARE(transition->visibleAccountIds,
                 QStringList({QStringLiteral("s2"), QStringLiteral("s3")}));
    }

    void overlappingProfilesReuseSharedAccount()
    {
        WorkspaceLayout layout = sampleLayout();
        layout.profiles[1].accountIds.prepend(QStringLiteral("s2"));
        layout.views[2].accountIds.prepend(QStringLiteral("s2"));
        QVERIFY(layout.validate());
        const auto transition = layout.transitionTo(QStringLiteral("s4view"));
        QVERIFY(transition.has_value());
        QCOMPARE(transition->disconnectAccountIds,
                 QStringList({QStringLiteral("s1"), QStringLiteral("s3")}));
        QCOMPARE(transition->connectAccountIds,
                 QStringList({QStringLiteral("s4")}));
    }

    void mergedDmSortingBelongsToTheViewNotIndividualAccounts()
    {
        WorkspaceLayout layout = sampleLayout();
        QCOMPARE(layout.views[0].directMessagesSorting, QStringLiteral("recent"));
        layout.views[0].directMessagesSorting = QStringLiteral("alpha");
        layout.views[0].sidebarCollapsed.insert(QStringLiteral("merged"), true);
        layout.views[0].sidebarCollapsed.insert(QStringLiteral("category"), false);
        QVERIFY(layout.validate());
        QCOMPARE(layout.views[1].directMessagesSorting, QStringLiteral("recent"));

        const QByteArray encoded = layout.toJson();
        QVERIFY(!encoded.isEmpty());
        const auto restored = WorkspaceLayout::fromJson(encoded);
        QVERIFY(restored.has_value());
        QCOMPARE(restored->views[0].directMessagesSorting, QStringLiteral("alpha"));
        QVERIFY(restored->views[0].sidebarCollapsed.value(QStringLiteral("merged")).toBool());
        QVERIFY(restored->views[0].sidebarCollapsed.contains(QStringLiteral("category")));
        QVERIFY(!restored->views[0].sidebarCollapsed.value(QStringLiteral("category")).toBool());
        QVERIFY(restored->views[1].sidebarCollapsed.isEmpty());
        QCOMPARE(restored->views[1].directMessagesSorting, QStringLiteral("recent"));
        QCOMPARE(restored->toJson(), encoded);

        // Older catalogs should not require a version bump or explicit
        // migration merely because a new view presentation setting exists.
        QJsonObject legacy = QJsonDocument::fromJson(encoded).object();
        QJsonArray views = legacy.value(QStringLiteral("views")).toArray();
        for (int i = 0; i < views.size(); ++i) {
            QJsonObject view = views.at(i).toObject();
            view.remove(QStringLiteral("directMessagesSorting"));
            views.replace(i, view);
        }
        legacy.insert(QStringLiteral("views"), views);
        const auto migrated = WorkspaceLayout::fromJson(
            QJsonDocument(legacy).toJson(QJsonDocument::Compact));
        QVERIFY(migrated.has_value());
        QCOMPARE(migrated->views[0].directMessagesSorting, QStringLiteral("recent"));

        layout.views[0].directMessagesSorting = QStringLiteral("manual");
        QVERIFY(!layout.validate());
        layout.views[0].directMessagesSorting.clear();
        QVERIFY(!layout.validate());
        QJsonObject malformed = QJsonDocument::fromJson(encoded).object();
        QJsonArray badViews = malformed.value(QStringLiteral("views")).toArray();
        QJsonObject badView = badViews.first().toObject();
        badView.insert(QStringLiteral("directMessagesSorting"), 42);
        badViews.replace(0, badView);
        malformed.insert(QStringLiteral("views"), badViews);
        QVERIFY(!WorkspaceLayout::fromJson(
            QJsonDocument(malformed).toJson(QJsonDocument::Compact)));
    }

    void stableIdsSurviveRenameAndRoundTrip()
    {
        WorkspaceLayout layout = sampleLayout();
        layout.accounts[0].name = QStringLiteral("Renamed server");
        layout.views[0].name = QStringLiteral("Renamed view");
        const QByteArray encoded = layout.toJson();
        QVERIFY(!encoded.isEmpty());
        auto restored = WorkspaceLayout::fromJson(encoded);
        QVERIFY(restored.has_value());
        QCOMPARE(restored->accounts[0].id, QStringLiteral("s1"));
        QCOMPARE(restored->accounts[0].name, QStringLiteral("Renamed server"));
        QCOMPARE(restored->views[0].id, QStringLiteral("merged"));
        QCOMPARE(restored->views[0].name, QStringLiteral("Renamed view"));
        QCOMPARE(restored->activeViewId, QStringLiteral("merged"));
        QCOMPARE(restored->toJson(), encoded);
    }

    void persistedAccountIdentityAndLegacyMigration()
    {
        WorkspaceLayout layout = sampleLayout();
        auto& account = layout.accounts[0];
        account.serverBaseUrl = QStringLiteral("https://chat.example.org/mm/");
        account.serverUserId = QStringLiteral("user-42");
        account.loginName = QStringLiteral("alice@example.org");
        QVERIFY(layout.validate());
        const QByteArray encoded = layout.toJson();
        QCOMPARE(QJsonDocument::fromJson(encoded).object().value(QStringLiteral("version")).toInt(), 2);
        QVERIFY(!encoded.contains("password"));
        QVERIFY(!encoded.contains("token"));
        auto restored = WorkspaceLayout::fromJson(encoded);
        QVERIFY(restored.has_value());
        QVERIFY(restored->accounts[0].hasConnectionIdentity());
        QCOMPARE(restored->accounts[0].id, QStringLiteral("s1"));
        QCOMPARE(restored->accounts[0].serverBaseUrl, account.serverBaseUrl);
        QCOMPARE(restored->accounts[0].serverUserId, account.serverUserId);
        QCOMPARE(restored->accounts[0].loginName, account.loginName);

        // Pre-v2 topology contains only an account ID and display name.
        QJsonObject legacy = QJsonDocument::fromJson(encoded).object();
        legacy.insert(QStringLiteral("version"), 1);
        QJsonArray records;
        for (const QJsonValue& item : legacy.value(QStringLiteral("accounts")).toArray()) {
            QJsonObject record = item.toObject();
            record.remove(QStringLiteral("serverBaseUrl"));
            record.remove(QStringLiteral("serverUserId"));
            record.remove(QStringLiteral("loginName"));
            records.append(record);
        }
        legacy.insert(QStringLiteral("accounts"), records);
        auto old = WorkspaceLayout::fromJson(
            QJsonDocument(legacy).toJson(QJsonDocument::Compact));
        QVERIFY(old.has_value());
        QCOMPARE(old->accounts[0].id, QStringLiteral("s1"));
        QVERIFY(!old->accounts[0].hasConnectionIdentity());
        QVERIFY(!old->accounts[0].isConfigured());
    }

    void configuredAccountSurvivesRestartAndPromotesInPlace()
    {
        WorkspaceLayout layout;
        const QString server = "https://a.invalid/base";
        const QStringList mirrors{"https://mirror.invalid/base"};
        QVERIFY(layout.configureAccount("a", server, "user-a", "Server A", mirrors));
        const QString view = layout.activeViewId;
        QCOMPARE(layout.activeProfileAccountIds(), QStringList{"a"});
        const auto json = layout.toJson();
        QVERIFY(!json.contains("password"));
        QVERIFY(!json.contains("token"));
        auto restored = WorkspaceLayout::fromJson(json);
        QVERIFY(restored);
        QCOMPARE(restored->toJson(), json);
        const auto* account = restored->account("a");
        QVERIFY(account && account->isConfigured());
        QVERIFY(!account->hasConnectionIdentity());
        QVERIFY(!restored->uniqueAccountForServer(server));
        QCOMPARE(account->serverBaseUrl, server);
        QCOMPARE(account->loginName, QString("user-a"));
        QCOMPARE(account->mirrors, mirrors);

        QVERIFY(!restored->resolveUnconfiguredAccount("a", "https://b.invalid", "remote-a", "user-a"));
        QVERIFY(!restored->resolveUnconfiguredAccount("a", server, "remote-a", "user-b"));
        QVERIFY(!restored->resolveUnconfiguredAccount("a", server, {}, "user-a"));
        QCOMPARE(restored->toJson(), json);
        QVERIFY(restored->resolveUnconfiguredAccount("a", server + "/", "remote-a", "user-a"));
        QCOMPARE(restored->activeViewId, view);
        QCOMPARE(restored->views.size(), 1);
        QCOMPARE(restored->views.first().accountIds, QStringList{"a"});
        account = restored->uniqueAccountForServer(server);
        QVERIFY(account && account->id == "a" && account->hasConnectionIdentity());
        QCOMPARE(account->mirrors, mirrors);
        QCOMPARE(account->serverUserId, QString("remote-a"));

        // Equal local settings are not proof of a duplicate remote identity.
        QVERIFY(restored->configureAccount("b", server, "user-a", "Server B", {}));
        const auto before = restored->toJson();
        QVERIFY(!restored->resolveUnconfiguredAccount("b", server, "remote-a", "user-a"));
        QCOMPARE(restored->toJson(), before);
        QVERIFY(restored->resolveUnconfiguredAccount("b", server, "remote-b", "user-a"));
    }

    void configurationChangeInvalidatesPreviousUserInPlace()
    {
        WorkspaceLayout layout;
        const QString server = "https://a.invalid";
        QCOMPARE(layout.upsertAuthenticatedAccount(server, "remote-a", "user-a", "A", "a"), QString("a"));
        QVERIFY(layout.saveSearch("a", {}, "term", "Search"));
        const auto view = layout.activeViewId;
        QVERIFY(layout.configureAccount("a", server + ":443/", "user-a", "B", {"https://mirror.invalid"}));
        const auto* account = layout.account("a");
        QCOMPARE(account->serverUserId, QString("remote-a"));
        QCOMPARE(account->serverBaseUrl, server);
        QVERIFY(!account->pendingSavedSearches.isEmpty());

        for (const bool changeServer : {false, true}) {
            auto edited = layout;
            const QString url = changeServer ? QString("https://b.invalid") : server;
            const QString login = changeServer ? "user-a" : "user-b";
            QVERIFY(edited.configureAccount("a", url, login, "C", {}));
            auto restored = WorkspaceLayout::fromJson(edited.toJson());
            QVERIFY(restored);
            QCOMPARE(restored->activeViewId, view);
            const auto* saved = restored->account("a");
            QVERIFY(saved && !saved->hasConnectionIdentity());
            QCOMPARE(saved->serverBaseUrl, url);
            QCOMPARE(saved->loginName, login);
            QVERIFY(saved->savedSearches.isEmpty() && saved->pendingSavedSearches.isEmpty());
            QVERIFY(saved->mirrors.isEmpty());
            QVERIFY(restored->resolveUnconfiguredAccount("a", url, "remote-b", login));
        }
    }

    void removalPrunesOnlyAffectedMemberships()
    {
        auto layout = sampleLayout();
        const auto original = layout.toJson();
        QVERIFY(layout.configureAccount("a", "https://a.invalid", "user-a", "A", {}));
        QCOMPARE(layout.activeViewId, QString("merged"));
        QVERIFY(layout.setProfileMember("sim", "a", true));
        QVERIFY(layout.setViewMember("merged", "a", true));
        layout.views.append({"pending", "sim", "Pending", {"a"}});
        QVERIFY(layout.selectView("pending"));
        QVERIFY(layout.removeAccount("a"));
        QCOMPARE(layout.toJson(), original);

        layout = {};
        QVERIFY(layout.configureAccount("a", "https://a.invalid", "user-a", "A", {}));
        QVERIFY(layout.configureAccount("b", "https://b.invalid", "user-b", "B", {}));
        const auto active = layout.activeViewId;
        QVERIFY(layout.setProfileMember(layout.profiles.first().id, "b", true));
        QVERIFY(layout.removeAccount("a"));
        QCOMPARE(layout.activeViewId, active);
        QCOMPARE(layout.views.first().accountIds, QStringList{"b"});
        QVERIFY(layout.validate());
        QVERIFY(layout.removeAccount("b"));
        QVERIFY(layout.accounts.isEmpty() && layout.profiles.isEmpty());
        QVERIFY(layout.views.isEmpty() && layout.activeViewId.isEmpty());
        QVERIFY(layout.toJson().isEmpty());
    }

    void removalRepairsLastProfileWithUnassignedAccount()
    {
        WorkspaceLayout layout;
        QVERIFY(!layout.upsertAuthenticatedAccount("https://a.invalid", "remote-a", "user-a", "A", "a").isEmpty());
        QVERIFY(layout.configureAccount("b", "https://b.invalid", "user-b", "B", {}));
        QVERIFY(layout.removeProfile(layout.profiles.first().id));
        QVERIFY(layout.validateEdit());
        QVERIFY(layout.removeAccount("b"));
        QVERIFY(layout.validate());
        QCOMPARE(layout.activeProfileAccountIds(), QStringList{"a"});
        QCOMPARE(layout.views.first().accountIds, QStringList{"a"});
        QVERIFY(layout.account("a")->hasConnectionIdentity());
        QVERIFY(layout.removeAccount("a"));
        QVERIFY(layout.toJson().isEmpty());
    }

    void rejectsUnsafeConfigurationAtomically()
    {
        WorkspaceLayout layout;
        const QString server = "https://a.invalid";
        QVERIFY(layout.configureAccount("a", server, "user-a", "A", {}));
        const auto original = layout.toJson();
        for (const QString& bad : QStringList{"file:///local", "https://user@a.invalid",
                "https://a.invalid?key=value", "https://a.invalid#part", "https://a.invalid\nhttps://b.invalid"}) {
            QVERIFY(!layout.configureAccount("a", bad, "user-a", "A", {}));
            QVERIFY(!layout.configureAccount("a", server, "user-a", "A", {bad}));
        }
        QVERIFY(!layout.configureAccount(" ", server, "user-a", "A", {}));
        QVERIFY(!layout.configureAccount("a", server, " ", "A", {}));
        QVERIFY(!layout.configureAccount("a", server, "user-a\nother", "A", {}));
        QVERIFY(!layout.configureAccount("a", server, "user-a", " ", {}));
        QCOMPARE(layout.toJson(), original);
    }

    void rejectsPartialDuplicateAndInvalidRemoteAccounts()
    {
        WorkspaceLayout layout = sampleLayout();
        auto& first = layout.accounts[0];
        first.serverBaseUrl = QStringLiteral("https://chat.example.org/mm");
        QVERIFY(!layout.validate());
        first.serverUserId = QStringLiteral("user-1");
        first.loginName = QStringLiteral("alice");
        QVERIFY(layout.validate());
        first.serverBaseUrl = QStringLiteral("file:///tmp/");
        QVERIFY(!layout.validate());
        first.serverBaseUrl = QStringLiteral("https://chat.example.org/mm");
        auto& second = layout.accounts[1];
        second.serverBaseUrl = QStringLiteral("https://CHAT.example.org:443/mm/");
        second.serverUserId = QStringLiteral("user-1");
        second.loginName = QStringLiteral("alice");
        QVERIFY(!layout.validate());
        second.serverUserId = QStringLiteral("user-2");
        QVERIFY(layout.validate());

        QJsonObject malformed = QJsonDocument::fromJson(layout.toJson()).object();
        QJsonArray records = malformed.value(QStringLiteral("accounts")).toArray();
        QJsonObject record = records[0].toObject();
        record.remove(QStringLiteral("serverUserId"));
        records.replace(0, record);
        malformed.insert(QStringLiteral("accounts"), records);
        QVERIFY(!WorkspaceLayout::fromJson(
            QJsonDocument(malformed).toJson(QJsonDocument::Compact)));
    }

    void badMembershipIsRejectedWithoutPartialActivation()
    {
        WorkspaceLayout layout = sampleLayout();
        layout.views[0].accountIds.append(QStringLiteral("s4"));
        QString error;
        QVERIFY(!layout.validate(&error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!layout.transitionTo(QStringLiteral("s4view")).has_value());
        QVERIFY(!layout.selectView(QStringLiteral("s4view")));
        QCOMPARE(layout.activeViewId, QStringLiteral("merged"));
        QVERIFY(layout.toJson().isEmpty());

        layout = sampleLayout();
        layout.views[0].accountIds.append(QStringLiteral("s2"));
        QVERIFY(!layout.validate());
        layout = sampleLayout();
        layout.profiles[0].accountIds.append(QStringLiteral("s1"));
        QVERIFY(!layout.validate());
    }

    void invalidIdsAndUnknownViewsAreRejected()
    {
        WorkspaceLayout layout = sampleLayout();
        QVERIFY(!layout.transitionTo(QStringLiteral("missing")).has_value());
        QVERIFY(!layout.selectView(QStringLiteral("missing")));
        layout.views[1].id = layout.views[0].id;
        QVERIFY(!layout.validate());
        layout = sampleLayout();
        layout.activeViewId = QStringLiteral("missing");
        QVERIFY(!layout.validate());
        layout = sampleLayout();
        layout.profiles[2].accountIds.clear();
        QVERIFY(!layout.validate());
    }

    void malformedOrFutureJsonIsRejected()
    {
        QString error;
        QVERIFY(!WorkspaceLayout::fromJson(QByteArrayLiteral("not json"), &error));
        QVERIFY(!error.isEmpty());
        const QByteArray encoded = sampleLayout().toJson();
        QByteArray future = encoded;
        future.replace("\"version\":2", "\"version\":3");
        QVERIFY(!WorkspaceLayout::fromJson(future, &error));
        QVERIFY(error.contains(QStringLiteral("version")));
        QByteArray badIds = encoded;
        badIds.replace("\"accountIds\":[\"s3\"]",
                       "\"accountIds\":[\"missing\"]");
        QVERIFY(!WorkspaceLayout::fromJson(badIds, &error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(WorkspaceLayoutTest)
#include "WorkspaceLayoutTest.moc"
