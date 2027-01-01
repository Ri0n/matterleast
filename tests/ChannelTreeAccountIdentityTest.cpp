#include <QtTest>


#include "channel-tree/ChannelTree.h"
#include "Settings.h"
#include "ui/NotificationExceptions.h"
#include "options/MLOptions.h"
#include "channel-tree/ChannelIcons.h"
#include <QApplication>
#include <QImage>
#include <QHelpEvent>
#include <QLocale>
#include <QToolTip>
#include <QScopeGuard>
#include "channel-tree/ChannelItemDelegate.h"
#include "backend/Backend.h"
#include "backend/AccountIdentity.h"
#include <QCryptographicHash>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include "AccountTestSession.h"
#include "FakeMattermostServer.h"
#include "backend/ConversationsManager.h"
#include "backend/DraftService.h"
#include <QJsonObject>
#include <QMenu>
#include <QScrollBar>
#include <QTimer>
#include <QAction>
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarTeamReconcile.h"

using namespace Mattermost;

namespace {

SidebarTreeNode* addRow(SidebarTreeNode* parent, SidebarItem::Kind kind,
                         const QString& remoteId)
{
    auto* row = new SidebarTreeNode;
    row->setData(SidebarItem::KindRole, int(kind));
    row->setData(SidebarItem::IdRole, remoteId);
    row->setData(SidebarItem::AccountIdRole, parent->data(SidebarItem::AccountIdRole));
    parent->addChild(row);
    return row;
}

SidebarTreeNode* addObservedChannel(SidebarChannelSources& sources, Account& account,
                                    const QString& teamId, SidebarTreeNode& parent, BackendChannel& channel)
{
    auto* row = insertSidebarChannel(parent, account.id(), teamId, channel.id,
                                     SidebarChannelSources::channelData(channel, account.conversations()));
    sources.observeChannel(account.id(), channel);
    return row;
}

} // namespace

class ChannelTreeAccountIdentityTest final : public QObject
{
    Q_OBJECT
private slots:
    void savedSidebarBeforeLogin_data()
    {
        QTest::addColumn<bool>("waitForSeed");
        QTest::addColumn<bool>("retry");
        QTest::newRow("saved owner") << true << false;
        QTest::newRow("keyring temporarily unavailable") << true << true;
        QTest::newRow("rejected before disk delivery") << false << false;
    }

    void savedSidebarBeforeLogin()
    {
        QFETCH(bool, waitForSeed);
        QFETCH(bool, retry);
        const auto server = QStringLiteral("https://sidebar.example.org/");
        WorkspaceLayout layout;
        const auto id = layout.upsertAuthenticatedAccount(server, QStringLiteral("owner"),
            QStringLiteral("alice"), QStringLiteral("Work"));
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* account = manager.account(id);
        QVERIFY(account);
        const auto hash = [](const QString& value) {
            return QString::fromLatin1(QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256).toHex());
        };
        const auto dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
            + QStringLiteral("/sidebar-accounts");
        QVERIFY(QDir().mkpath(dir));
        QFile file(dir + QLatin1Char('/') + hash(id) + QStringLiteral(".json"));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        const auto cleanup = qScopeGuard([&] { file.remove(); });
        const QJsonObject team{{"id", "space"}, {"display_name", "Cached team"}, {"name", "space"}};
        const QJsonObject channel{{"id", "room"}, {"type", "O"}, {"team_id", "space"}, {"name", "room"}};
        const QJsonObject dm{{"id", "dm"}, {"type", "D"}, {"name", "peer"}, {"display_name", "Peer"}};
        const QJsonObject self{{"id", "personal"}, {"type", "D"}, {"name", "owner"}};
        const QJsonObject group{{"id", "gm"}, {"type", "G"}, {"name", "group"}, {"display_name", "A, B"}};
        const QJsonObject catalog{{"teams", QJsonArray{team}}, {"channels", QJsonArray{channel, dm, group, self}},
                                  {"users", QJsonArray{}}};
        const QJsonObject categories{{"categories", QJsonArray{}}, {"order", QJsonArray{}}};
        const QJsonObject sidebar{{"teams", QJsonObject{{"space", categories}}},
                                  {"memberships", QJsonArray{}}, {"preferences", QJsonArray{}}};
        const auto identity = accountIdentityKey(server, QStringLiteral("owner"));
        const QJsonObject snapshot{{"version", 1}, {"identity", hash(identity)},
                                   {"catalog", catalog}, {"sidebar", sidebar}};
        const auto bytes = QJsonDocument(snapshot).toJson();
        QCOMPARE(file.write(bytes), qint64(bytes.size()));
        file.close();

        ChannelTree tree;
        tree.setAccountManager(manager);
        QVERIFY(tree.registerAccount(*account));
        QVERIFY(tree.setVisibleAccountRoots({id}));
        QVERIFY(AccountTestSession::beginSavedRestore(*account));
        auto& storage = *account->storage();
        if (retry)
            AccountTestSession::failSavedRestore(*account, true);
        if (waitForSeed) {
            QTRY_VERIFY(storage.getTeamById(QStringLiteral("space")));
            QCOMPARE(tree.sidebarModel()->teamRows().size(), 1);
            QVERIFY(!account->backend());
            QVERIFY(!storage.loginUser);
            QVERIFY(storage.sidebarPersonalChannel());
            QCOMPARE(storage.sidebarPersonalChannel()->id, QStringLiteral("personal"));
            QVERIFY(!account->conversations().visibleDirectConversationIds().contains(QStringLiteral("personal")));
            QVERIFY(storage.channelMembershipUnconfirmed(QStringLiteral("room")));
            QVERIFY(!tree.openChannelForAccount(QStringLiteral("room"), id));
            QVERIFY(storage.getDirectChannelByUserId(QStringLiteral("peer")));
            QVERIFY(storage.channelMembershipUnconfirmed(QStringLiteral("dm")));
            auto* gm = storage.getChannelById(QStringLiteral("gm"));
            QVERIFY(gm);
            QCOMPARE(gm->display_name, QStringLiteral("A, B"));
            QVERIFY(storage.channelMembershipUnconfirmed(gm->id));
        }
        if (retry)
            QVERIFY(AccountTestSession::beginSavedRestore(*account));
        AccountTestSession::failSavedRestore(*account, false);
        QCoreApplication::processEvents();
        QVERIFY(!file.exists());
        QVERIFY(storage.teams.empty());
        QVERIFY(storage.channels.isEmpty());
        QVERIFY(tree.sidebarModel()->teamRows().isEmpty());
        QVERIFY(!account->conversations().teamState(QStringLiteral("space")));
    }

    void visiblePresenceRecoversWithoutOpeningDirectChat()
    {
        Test::FakeMattermostServer server("self");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        server.presenceRows = QJsonArray{QJsonObject{{"user_id", "peer"}, {"status", "away"}},
                                         QJsonObject{{"user_id", "hidden"}, {"status", "online"}}};
        SingleAccountTestSession fixture(QStringLiteral("sidebar-presence"));
        fixture.backend.networkSession().setHost(server.origin());
        auto& storage = fixture.backend.getStorage();
        QVERIFY(storage.addUser({{"id", "self"}, {"username", "self"}}, true));
        ChannelTree tree;
        QVERIFY(tree.registerAccount(fixture.account));
        const auto addDirect = [&](const QString& peer) {
            auto* user = storage.addUser({{"id", peer}, {"username", peer}});
            user->status = QStringLiteral("offline");
            auto* dm = storage.addDirectChannel({{"id", "dm-" + peer}, {"type", "D"}, {"name", "self__" + peer}});
            return addObservedChannel(tree._sources, fixture.account, {},
                                      *tree.sidebarModel()->rootNode(), *dm);
        };
        auto* one = addDirect(QStringLiteral("peer"));
        auto* hidden = addDirect(QStringLiteral("hidden"));
        QVERIFY(one && hidden);
        tree.setNodeHidden(hidden, true);
        const auto hiddenRevision = storage.getUserById("hidden")->statusRevision;
        tree.resize(320, 200);
        tree.show();
        QTRY_VERIFY(!tree.viewport()->visibleRegion().isEmpty());
        tree.refreshVisiblePresence();
        QTRY_COMPARE(one->data(SidebarItem::PresenceRole).toString(), QStringLiteral("away"));
        QCOMPARE(hidden->data(SidebarItem::PresenceRole).toString(), QStringLiteral("offline"));
        QCOMPARE(storage.getUserById("hidden")->statusRevision, hiddenRevision);
        const auto revision = storage.getUserById("peer")->statusRevision;
        tree.hide();
        tree.refreshVisiblePresence();
        QCOMPARE(storage.getUserById("peer")->statusRevision, revision);
    }

    void customStatusTooltipUsesLiveAccountScopedProfile()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(first);
        auto secondSession = AccountTestSession::create(second);
        ChannelTree tree;
        QVERIFY(tree.registerAccount(first));
        QVERIFY(tree.registerAccount(second));
        auto* peerA = first.storage()->addUser({{"id", "peer"}, {"username", "peer"}});
        auto* peerB = second.storage()->addUser({{"id", "peer"}, {"username", "peer"}});
        QVERIFY(peerA && peerB);
        const auto deadline = QDateTime::currentDateTimeUtc().addDays(1);
        peerA->props.customStatus.emoji = QStringLiteral(":coffee:");
        peerA->props.customStatus.text = QStringLiteral("Status <b>A</b> & more");
        peerA->props.customStatus.expiresAt = deadline.toString(Qt::ISODate);
        peerB->props.customStatus.text = QStringLiteral("Status B");
        peerB->props.customStatus.expiresAt = QStringLiteral("0001-01-01T00:00:00Z");
        const auto makeRow = [&](const QString& account) {
            auto* row = tree.appendNode();
            row->setText(QStringLiteral("User"));
            row->setData(SidebarItem::KindRole, int(SidebarItem::Channel));
            row->setData(SidebarItem::IdRole, QStringLiteral("same-dm"));
            row->setData(SidebarItem::AccountIdRole, account);
            row->setData(SidebarItem::UserIdRole, QStringLiteral("peer"));
            return tree.indexFromItem(row);
        };
        const QPersistentModelIndex a(makeRow(QStringLiteral("a")));
        const QPersistentModelIndex b(makeRow(QStringLiteral("b")));
        const auto expectedA = tree.customStatusToolTip(a);
        QVERIFY(expectedA.contains(QStringLiteral(":coffee:")));
        QVERIFY(expectedA.contains(QStringLiteral("Status &lt;b&gt;A&lt;/b&gt; &amp; more")));
        QVERIFY(expectedA.contains(QLocale().toString(
            QDateTime::fromString(peerA->props.customStatus.expiresAt, Qt::ISODate).toLocalTime(),
            QLocale::ShortFormat).toHtmlEscaped()));
        QCOMPARE(tree.customStatusToolTip(b), QStringLiteral("<p>Status B</p>"));

        // A resolved emoji is embedded from the owning row, not fetched.
        auto* rowA = tree.itemFromIndex(a);
        QVERIFY(rowA);
        QPixmap emoji(18, 18);
        emoji.fill(Qt::green);
        rowA->setData(SidebarItem::CustomStatusNameRole, QStringLiteral("coffee"));
        rowA->setData(SidebarItem::CustomStatusEmojiRole, emoji);
        const auto imageTip = tree.customStatusToolTip(a);
        QVERIFY(imageTip.contains(QStringLiteral("data:image/png;base64,")));
        QVERIFY(imageTip.contains(QStringLiteral("Status &lt;b&gt;A&lt;/b&gt; &amp; more")));
        QVERIFY(!tree.customStatusToolTip(b).contains(QStringLiteral("data:image")));
        rowA->setData(SidebarItem::CustomStatusEmojiRole, QVariant());

        tree.resize(400, 200);
        tree.show();
        QCoreApplication::processEvents();
        const auto rect = tree.visualRect(a);
        QVERIFY(rect.isValid());
        const auto pos = QPoint(rect.left() + 8, rect.center().y());
        QHelpEvent event(QEvent::ToolTip, pos, tree.viewport()->mapToGlobal(pos));
        QApplication::sendEvent(tree.viewport(), &event);
        QCOMPARE(QToolTip::text(), expectedA);
        QToolTip::hideText();

        // Expiry and clear are evaluated on hover even if no new status event
        // has been received. Other occurrences/accounts stay independent.
        peerA->props.customStatus.expiresAt = deadline.addDays(-2).toString(Qt::ISODate);
        QVERIFY(tree.customStatusToolTip(a).isEmpty());
        QCOMPARE(tree.customStatusToolTip(b), QStringLiteral("<p>Status B</p>"));
        peerA->props.customStatus.expiresAt.clear();
        peerA->props.customStatus.text.clear();
        QCOMPARE(tree.customStatusToolTip(a), QStringLiteral("<p>:coffee:</p>"));
        peerA->props.customStatus.emoji.clear();
        QVERIFY(tree.customStatusToolTip(a).isEmpty());
        QVERIFY(tree.customStatusToolTip(QModelIndex()).isEmpty());
    }

    void draftCountUpdatesEveryTeamOfTheOwningAccount()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("draft-counter"));
        auto session = AccountTestSession::create(account);
        account.storage()->addUser({{"id", "self"}, {"username", "self"}}, true);
        SidebarChannelSources sources;
        SidebarTreeModel model;
        sources.bindActivity(model);
        QVERIFY(sources.attach(account, *session));

        auto makeTeam = [&](const QString& id) {
            auto* team = model.rootNode()->appendChild();
            team->setData(SidebarItem::KindRole, SidebarItem::Team);
            team->setData(SidebarItem::AccountIdRole, account.id());
            team->setData(SidebarItem::IdRole, id);
            team->setData(SidebarItem::TeamIdRole, id);
            sources.reconcileTeam(account.id(), *team, {}, false, nullptr, {});
            return sidebarDraftsRow(*team);
        };
        auto* first = makeTeam(QStringLiteral("one"));
        auto* second = makeTeam(QStringLiteral("two"));
        QVERIFY(first && second);
        auto& drafts = account.drafts();
        const auto channel = QStringLiteral("draft-counter-channel");
        const auto thread = QStringLiteral("draft-counter-thread");
        drafts.removeDraft(channel, {});
        drafts.removeDraft(channel, thread);
        const int baseline = drafts.draftCount();
        const auto verify = [&](int count) {
            QCOMPARE(first->data(SidebarItem::DraftCountRole).toInt(), count);
            QCOMPARE(second->data(SidebarItem::DraftCountRole).toInt(), count);
        };
        verify(baseline);
        drafts.updateDraft(channel, {}, QStringLiteral("draft"), {});
        verify(baseline + 1);
        drafts.updateDraft(channel, {}, QStringLiteral("edited draft"), {});
        verify(baseline + 1);
        drafts.updateDraft(channel, thread, {}, {}, {QStringLiteral("/attachment.txt")});
        verify(baseline + 2);
        drafts.removeDraft(channel, {});
        verify(baseline + 1);
        drafts.removeDraft(channel, thread);
        verify(baseline);
    }

    void expandedChannelGeometryTracksTheSetting()
    {
        auto* compact = MLOptions::instance()->optionObject<bool>(SIDEBAR_COMPACT, true);
        const auto saved = compact->value();
        const auto restore = qScopeGuard([&] { compact->setValue(saved); });
        compact->setValue(true);
        ChannelTree tree;
        const int original = tree.indentation();
        compact->setValue(false);
        QCOMPARE(tree.indentation(), 0);
        auto* server = tree.appendNode();
        server->setData(SidebarItem::KindRole, int(SidebarItem::AccountRoot));
        server->setText(QStringLiteral("Server A"));
        auto* category = addRow(server, SidebarItem::Category, QStringLiteral("category-a"));
        auto* channel = addRow(category, SidebarItem::Channel, QStringLiteral("channel-a"));
        tree.setNodeExpanded(server, true);
        tree.setNodeExpanded(category, true);
        tree.resize(280, 240);
        tree.show();
        QCoreApplication::processEvents();
        const auto rect = tree.visualItemRect(category);
        QVERIFY(rect.isValid());
        QVERIFY(tree.visualItemRect(channel).isValid());
        QCOMPARE(rect.left(), tree.visualItemRect(server).left());
        QCOMPARE(tree.visualItemRect(channel).left(), rect.left());
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(12, rect.center().y()));
        QTRY_VERIFY(tree.visualItemRect(channel).isEmpty());
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(12, rect.center().y()));
        QTRY_VERIFY(!tree.visualItemRect(channel).isEmpty());
        compact->setValue(true);
        QCOMPARE(tree.indentation(), original);

        for (const auto& icon : {ChannelIcons::thread(), ChannelIcons::privateChannel(),
                                 ChannelIcons::groupConversation()}) {
            for (int edge : {36, 54, 72}) {
                const auto pm = icon.pixmap(edge, edge);
                QVERIFY(pm.width() >= edge);
                QVERIFY(pm.height() >= edge);
            }
        }
    }

    void publicAndGroupIconsUsePaletteNotSystemTheme()
    {
        const auto old = QApplication::palette();
        const auto restore = qScopeGuard([&] { QApplication::setPalette(old); });
        for (const QColor& foreground : {QColor("#202020"), QColor("#eeeeee")}) {
            auto palette = old;
            palette.setColor(QPalette::Text, foreground);
            QApplication::setPalette(palette);
            const auto group = ChannelIcons::conversation(BackendChannel::groupChannel);
            const auto channel = ChannelIcons::conversation(BackendChannel::publicChannel);
            const auto image = group.pixmap(24, 24).toImage();
            QVERIFY(!image.isNull());
            QCOMPARE(image, channel.pixmap(24, 24).toImage());
            int ink = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const auto pixel = image.pixelColor(x, y);
                    if (pixel.alpha() < 200)
                        continue;
                    ++ink;
                    QVERIFY(qAbs(pixel.red() - foreground.red()) <= 2);
                    QVERIFY(qAbs(pixel.green() - foreground.green()) <= 2);
                    QVERIFY(qAbs(pixel.blue() - foreground.blue()) <= 2);
                }
            }
            QVERIFY(ink > 10);
            QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
        }
    }

    void categoryDelegatePreservesAccountForMenuAndAction()
    {
        ChannelTree tree;
        tree.resize(420, 180);
        auto* category = tree.appendNode();
        category->setText(QStringLiteral("Category"));
        category->setData(SidebarItem::KindRole, int(SidebarItem::Category));
        category->setData(SidebarItem::AccountIdRole, QStringLiteral("server-b"));
        category->setData(SidebarItem::TeamIdRole, QStringLiteral("same-team-id"));
        category->setData(SidebarItem::IdRole, QStringLiteral("same-category-id"));
        category->setData(SidebarItem::CategoryActionRole, true);
        category->setData(SidebarItem::CategoryMenuRole, true);
        auto* delegate = qobject_cast<ChannelItemDelegate*>(tree.itemDelegate());
        QVERIFY(delegate);
        QSignalSpy menuSpy(delegate, &ChannelItemDelegate::categoryMenuRequested);
        QSignalSpy actionSpy(delegate, &ChannelItemDelegate::categoryActionRequested);
        tree.show();
        QCoreApplication::processEvents();
        const QRect rect = tree.visualItemRect(category);
        QVERIFY(rect.isValid());
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(rect.right() - 45, rect.center().y()));
        QCOMPARE(menuSpy.count(), 1);
        QCOMPARE(menuSpy.takeFirst(),
                 (QList<QVariant>{QStringLiteral("server-b"),
                                  QStringLiteral("same-team-id"),
                                  QStringLiteral("same-category-id")}));
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(rect.right() - 15, rect.center().y()));
        QCOMPARE(actionSpy.count(), 1);
        QCOMPARE(actionSpy.takeFirst(),
                 (QList<QVariant>{QStringLiteral("server-b"),
                                  QStringLiteral("same-team-id"),
                                  QStringLiteral("same-category-id")}));
    }

    void combinedSearchUpdatesEachBackendWithoutModelReset()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        QSignalSpy resets(tree.model(), &QAbstractItemModel::modelReset);

        tree.setConversationSearchTerm(QStringLiteral("engineering"));
        QVERIFY(firstAccount.conversations().conversationSearchActive());
        QVERIFY(secondAccount.conversations().conversationSearchActive());
        tree.setConversationSearchTerm(QString());
        QVERIFY(!firstAccount.conversations().conversationSearchActive());
        QVERIFY(!secondAccount.conversations().conversationSearchActive());
        QCOMPARE(resets.count(), 0);
    }

    void failedAdmissionReportsExactAccount()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        QSignalSpy completed(&tree, &ChannelTree::storedChannelOpenFinished);
        tree.openStoredChannelForAccount(QStringLiteral("same-id"), QStringLiteral("b"));
        tree.openStoredChannelForAccount(QStringLiteral("same-id"), QStringLiteral("a"));
        QCOMPARE(completed.count(), 2);
        QCOMPARE(completed.takeFirst(), (QList<QVariant>{
            QStringLiteral("b"), QStringLiteral("same-id"), false}));
        QCOMPARE(completed.takeFirst(), (QList<QVariant>{
            QStringLiteral("a"), QStringLiteral("same-id"), false}));
    }

    void teamExecutionContextDoesNotLeakAcrossAccounts()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        auto& a = first.getStorage();
        auto& b = second.getStorage();
        QVERIFY(a.addUser({{"id", "self"}, {"username", "self"}}, true));
        QVERIFY(b.addUser({{"id", "self"}, {"username", "self"}}, true));
        QVERIFY(a.addTeam({{"id", "same-team"}}));
        QVERIFY(b.addTeam({{"id", "same-team"}}));
        QVERIFY(b.addTeam({{"id", "first-team"}}));
        auto* dmA = a.addOwnChannel({{"id", "same-dm"}, {"type", "G"}});
        auto* dmB = b.addOwnChannel({{"id", "same-dm"}, {"type", "G"}});
        QVERIFY(dmA && dmB);
        auto* root = tree.appendNode();
        root->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        root->setData(SidebarItem::TeamIdRole, QStringLiteral("same-team"));
        tree.setRootIndex(tree.indexFromItem(root));
        QCOMPARE(tree.teamContextFor(*dmA), QStringLiteral("same-team"));
        // Identical remote team ID is not evidence of a shared selection.
        QCOMPARE(tree.teamContextFor(*dmB), QStringLiteral("first-team"));
        QCOMPARE(tree.teamContextFor(*dmB, QStringLiteral("same-team")), QStringLiteral("same-team"));
        QCOMPARE(tree.teamContextFor(*dmB, QStringLiteral("unknown-team")), QStringLiteral("first-team"));
    }

    void backendBindingsAreAccountQualified()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        ChannelTree tree;
        auto* firstRow = tree.appendNode();
        auto* secondRow = tree.appendNode();
        firstRow->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        secondRow->setData(SidebarItem::AccountIdRole, QStringLiteral("b"));
        firstRow->setData(SidebarItem::IdRole, QStringLiteral("same-id"));
        secondRow->setData(SidebarItem::IdRole, QStringLiteral("same-id"));

        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(!tree.registerAccountBackend(QStringLiteral("a"), second));
        QVERIFY(!tree.registerAccountBackend(QStringLiteral("c"), first));
        QVERIFY(tree.backendForAccount(QString()) == nullptr);
        QCOMPARE(tree.backendForRow(firstRow), &first);
        QCOMPARE(tree.backendForRow(secondRow), &second);
        QCOMPARE(tree.accountIdForBackend(&first), QStringLiteral("a"));
        QCOMPARE(tree.accountIdForBackend(&second), QStringLiteral("b"));

        // Removing an account binding cannot redirect its rows to the
        // remaining server, even when the remote channel IDs are identical.
        tree.unregisterAccountBackend(QStringLiteral("a"), &second);
        QCOMPARE(tree.backendForRow(firstRow), &first);
        tree.unregisterAccountBackend(QStringLiteral("a"), &first);
        QVERIFY(tree.backendForRow(firstRow) == nullptr);
        QCOMPARE(tree.backendForRow(secondRow), &second);
        QVERIFY(tree.registerAccount(firstAccount));
    }

    void unqualifiedRoutingIsLimitedToSingleAccountViews()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        ChannelTree tree;
        // A single-account view has one unambiguous route.
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QCOMPARE(tree.backendForAccount(QString()), &first);
        QCOMPARE(tree.backendForAccount(QStringLiteral("a")), &first);
        QCOMPARE(tree.backendInstance(), &first);

        // A merged view must not route unqualified actions to the primary.
        QVERIFY(tree.registerAccount(secondAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        QVERIFY(tree.backendForAccount(QString()) == nullptr);
        QVERIFY(tree.backendInstance() == nullptr);
        QCOMPARE(tree.backendForAccount(QStringLiteral("a")), &first);
        QCOMPARE(tree.backendForAccount(QStringLiteral("b")), &second);

        // Returning to a single-account view restores the unique route.
        QSignalSpy resets(tree.model(), &QAbstractItemModel::modelReset);
        tree.unregisterAccountBackend(QStringLiteral("b"), &second);
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QCOMPARE(tree.backendForAccount(QString()), &first);
        QCOMPARE(tree.backendInstance(), &first);
        QCOMPARE(resets.count(), 0);
    }


    void accountCatalogKeepsCanonicalChannelsAcrossTeams()
    {
        Storage storage;
        storage.addUser({{QStringLiteral("id"), QStringLiteral("self")},
                         {QStringLiteral("username"), QStringLiteral("self")}}, true);
        QVERIFY(storage.addTeam({{QStringLiteral("id"), QStringLiteral("team-1")}}));
        QVERIFY(storage.addTeam({{QStringLiteral("id"), QStringLiteral("team-2")}}));
        const QJsonObject dm {
            {QStringLiteral("id"), QStringLiteral("shared-dm")},
            {QStringLiteral("name"), QStringLiteral("self__peer")},
            {QStringLiteral("type"), QStringLiteral("D")}
        };
        auto* first = storage.addOwnChannel(dm);
        QVERIFY(first);
        QCOMPARE(storage.addOwnChannel(dm), first);
        QCOMPARE(storage.directChannels.channels.size(), size_t(1));
        const QJsonObject team {
            {QStringLiteral("id"), QStringLiteral("team-channel")},
            {QStringLiteral("team_id"), QStringLiteral("team-1")},
            {QStringLiteral("type"), QStringLiteral("O")}
        };
        auto* serverChannel = storage.addOwnChannel(team);
        QVERIFY(serverChannel);
        QCOMPARE(storage.addOwnChannel(team), serverChannel);
        QCOMPARE(storage.getTeamById(QStringLiteral("team-1"))->channels.size(),
                 size_t(1));
        QCOMPARE(storage.getTeamById(QStringLiteral("team-2"))->channels.size(),
                 size_t(0));
        QVERIFY(!storage.addOwnChannel({{QStringLiteral("id"), QStringLiteral("orphan")},
                                        {QStringLiteral("type"), QStringLiteral("O")},
                                        {QStringLiteral("team_id"), QStringLiteral("absent")}}));
        // Clearing an old team snapshot must not leave a dangling pointer in
        // the account's global channel index.
        storage.eraseTeam(QStringLiteral("team-1"));
        QVERIFY(!storage.getChannelById(QStringLiteral("team-channel")));
        const QJsonObject replacement {
            {QStringLiteral("id"), QStringLiteral("team-channel")},
            {QStringLiteral("team_id"), QStringLiteral("team-2")},
            {QStringLiteral("type"), QStringLiteral("O")}
        };
        QVERIFY(storage.addOwnChannel(replacement));
        QCOMPARE(storage.getTeamById(QStringLiteral("team-2"))->channels.size(),
                 size_t(1));
    }

    void storedConversationAdmissionOnlyNotifiesActualCategoryChanges()
    {
        Storage storage;
        storage.addUser({{"id", "self"}, {"username", "self"}}, true);
        auto* group = storage.addOwnChannel({
            {"id", "group"}, {"type", "G"}, {"display_name", "Group"}});
        QVERIFY(group);
        ConversationsManager sidebar(storage);
        for (const QString& teamId : {QStringLiteral("team-a"), QStringLiteral("team-b")}) {
            SidebarCategory direct;
            direct.id = QStringLiteral("direct");
            direct.teamId = teamId;
            direct.type = QStringLiteral("direct_messages");
            direct.channelIds = QStringList {QStringLiteral("other")};
            SidebarTeamState state;
            state.categories.insert(direct.id, direct);
            state.order << direct.id;
            if (teamId == QStringLiteral("team-a")) {
                SidebarCategory custom;
                custom.id = QStringLiteral("custom");
                custom.teamId = teamId;
                custom.type = QStringLiteral("custom");
                custom.channelIds = QStringList {QStringLiteral("before"), group->id};
                state.categories.insert(custom.id, custom);
                state.order << custom.id;
            }
            sidebar.applyLocalTeamState(teamId, state);
        }

        QSignalSpy changed(&sidebar, &ConversationsManager::categoriesChanged);
        sidebar.admitStoredConversation(*group);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.first().at(0).toString(), QStringLiteral("team-b"));
        QCOMPARE(sidebar.teamState("team-a")->category("custom")->channelIds,
                 (QStringList {QStringLiteral("before"), group->id}));
        QCOMPARE(sidebar.teamState("team-b")->category("direct")->channelIds,
                 (QStringList {group->id, QStringLiteral("other")}));
        sidebar.admitStoredConversation(*group);
        QCOMPARE(changed.count(), 1);
    }

    void sharedVisibilityUsesAccountCatalogAndCapsReadHistory()
    {
        Storage storage;
        storage.addUser({{QStringLiteral("id"), QStringLiteral("self")},
                         {QStringLiteral("username"), QStringLiteral("self")}}, true);

        // No teams or categories: group conversations belong to the account.
        for (int i = 0; i < 45; ++i) {
            const QString id = QStringLiteral("group-%1").arg(i);
            QVERIFY(storage.addOwnChannel({
                {QStringLiteral("id"), id},
                {QStringLiteral("type"), QStringLiteral("G")},
                {QStringLiteral("display_name"),
                 QStringLiteral("self, user-%1").arg(i)},
                {QStringLiteral("last_post_at"), 1000 + i}}));
        }
        ConversationsManager sidebar(storage);
        const QStringList visible = sidebar.visibleDirectConversationIds();
        QCOMPARE(visible.size(), 40);
        QCOMPARE(visible.first(), QStringLiteral("group-44"));
        QCOMPARE(visible.last(), QStringLiteral("group-5"));

        // The self conversation has a Personal row, not a duplicate DM row.
        QVERIFY(storage.addOwnChannel({
            {QStringLiteral("id"), QStringLiteral("self-channel")},
            {QStringLiteral("type"), QStringLiteral("D")},
            {QStringLiteral("name"), QStringLiteral("self__self")}}));
        QVERIFY(!sidebar.visibleDirectConversationIds().contains(
            QStringLiteral("self-channel")));

        // A waitForSeed directory search must not be constrained to the 40
        // most recent conversations or to any team's sidebar categories.
        sidebar.setConversationSearchTerm(
            QStringLiteral("user-0"));
        const QStringList matches = sidebar.visibleDirectConversationIds();
        QCOMPARE(matches.size(), 1);
        QCOMPARE(matches.first(), QStringLiteral("group-0"));
        QCOMPARE(sidebar.visibleDirectConversationIds(nullptr, false), visible);
    }

    void mergedViewRejectsUnqualifiedActionsWithOnlyOneBackendOnline()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto firstSession = AccountTestSession::create(firstAccount);
        Backend& first = *firstSession;
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QCOMPARE(tree.backendInstance(), &first);
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        QVERIFY(tree.backendForAccount(QString()) == nullptr);
        QVERIFY(tree.backendInstance() == nullptr);
        // Even an explicit API cannot guess a missing account ID in a
        // merged View; only the old singleton slots allow omission.
        auto* row = tree.appendNode();
        row->setData(SidebarItem::KindRole, int(SidebarItem::Channel));
        row->setData(SidebarItem::IdRole, QStringLiteral("sample"));
        row->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        tree.openChannelForAccount(QStringLiteral("sample"), {});
        QVERIFY(tree.currentItem() == nullptr);
        tree.openStoredChannelForAccount(QStringLiteral("sample"), {});
        QVERIFY(tree.currentItem() == nullptr);
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QCOMPARE(tree.backendForAccount(QString()), &first);
        QCOMPARE(tree.backendInstance(), &first);
    }

    void searchOnlyTouchesVisibleAccounts()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        tree.setConversationSearchTerm(QStringLiteral("foo"));
        QVERIFY(firstAccount.conversations().conversationSearchActive());
        QVERIFY(secondAccount.conversations().conversationSearchActive());
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        tree.setConversationSearchTerm(QString());
        QVERIFY(!firstAccount.conversations().conversationSearchActive());
        QVERIFY(secondAccount.conversations().conversationSearchActive());
    }

    void accountRootTransitionsPreserveTeamOrder()
    {
        ChannelTree tree;
        auto addTeam = [&tree](const QString& account, const QString& id) {
            auto* team = tree.appendNode();
            team->setData(SidebarItem::KindRole, int(SidebarItem::Team));
            team->setData(SidebarItem::AccountIdRole, account);
            team->setData(SidebarItem::IdRole, id);
            return team;
        };
        SidebarTreeNode* a1 = addTeam(QStringLiteral("a"), QStringLiteral("a1"));
        SidebarTreeNode* b1 = addTeam(QStringLiteral("b"), QStringLiteral("b1"));
        SidebarTreeNode* a2 = addTeam(QStringLiteral("a"), QStringLiteral("a2"));
        SidebarTreeNode* b2 = addTeam(QStringLiteral("b"), QStringLiteral("b2"));
        QSignalSpy resets(tree.model(), &QAbstractItemModel::modelReset);
        for (int cycle = 0; cycle < 3; ++cycle) {
            QVERIFY(tree.setVisibleAccountRoots(
                {QStringLiteral("a"), QStringLiteral("b")}));
            QCOMPARE(tree.topLevelItem(0)->childCount(), 2);
            QCOMPARE(tree.topLevelItem(1)->childCount(), 2);
            QCOMPARE(tree.topLevelItem(0)->childNode(0), a1);
            QCOMPARE(tree.topLevelItem(0)->childNode(1), a2);
            QCOMPARE(tree.topLevelItem(1)->childNode(0), b1);
            QCOMPARE(tree.topLevelItem(1)->childNode(1), b2);
            QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
            QVERIFY(tree.indexOfTopLevelItem(a1) < tree.indexOfTopLevelItem(a2));
            QVERIFY(tree.indexOfTopLevelItem(b1) < tree.indexOfTopLevelItem(b2));
        }
        QCOMPARE(resets.count(), 0);
    }

    void accountRootsPreserveLiveRowsAndSelection()
    {
        ChannelTree tree;
        auto* first = tree.appendNode();
        first->setData(SidebarItem::KindRole, int(SidebarItem::Team));
        first->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        first->setData(SidebarItem::IdRole, QStringLiteral("shared-team"));
        auto* category = addRow(first, SidebarItem::Category, QStringLiteral("category"));
        auto* channel = addRow(category, SidebarItem::Channel, QStringLiteral("shared-id"));
        auto* second = tree.appendNode();
        second->setData(SidebarItem::KindRole, int(SidebarItem::Team));
        second->setData(SidebarItem::AccountIdRole, QStringLiteral("b"));
        second->setData(SidebarItem::IdRole, QStringLiteral("shared-team"));
        auto* secondChannel = addRow(second, SidebarItem::Channel,
                                     QStringLiteral("shared-id"));
        tree.setCurrentItem(channel);
        QAbstractItemModel* const oldModel = tree.model();
        QSignalSpy resets(tree.model(), &QAbstractItemModel::modelReset);
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")},
                                            {{QStringLiteral("a"), QStringLiteral("Alpha")},
                                             {QStringLiteral("b"), QStringLiteral("Beta")}}));
        QCOMPARE(tree.model(), oldModel);
        QCOMPARE(tree.topLevelItemCount(), 3);
        QCOMPARE(tree.topLevelItem(2)->data(SidebarItem::KindRole).toInt(),
                 int(SidebarItem::SharedConversations));
        auto* aRoot = tree.topLevelItem(0);
        auto* bRoot = tree.topLevelItem(1);
        QCOMPARE(aRoot->data(SidebarItem::KindRole).toInt(),
                 int(SidebarItem::AccountRoot));
        QCOMPARE(aRoot->text(), QStringLiteral("Alpha"));
        QCOMPARE(bRoot->text(), QStringLiteral("Beta"));
        QCOMPARE(first->parentNode(), aRoot);
        QCOMPARE(second->parentNode(), bRoot);
        QCOMPARE(category->parentNode(), first);
        QCOMPARE(channel->parentNode(), category);
        QCOMPARE(secondChannel->parentNode(), second);
        QCOMPARE(tree.currentItem(), channel);
        QCOMPARE(resets.count(), 0);

        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")},
                                            {{QStringLiteral("a"), QStringLiteral("A")},
                                             {QStringLiteral("b"), QStringLiteral("B")}}));
        QCOMPARE(tree.topLevelItem(0), aRoot);
        QCOMPARE(aRoot->text(), QStringLiteral("A"));
        QCOMPARE(tree.currentItem(), channel);
        QCOMPARE(resets.count(), 0);

        // A team materialized after the first snapshot goes under its server.
        auto* late = ensureSidebarTeam(*tree.sidebarModel(), QStringLiteral("b"),
                                       QStringLiteral("late-team"), QStringLiteral("Team C")).first;
        QVERIFY(late);
        QCOMPARE(late->parentNode(), bRoot);

        // A singleton View restores the original team-root hierarchy.
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QCOMPARE(tree.topLevelItemCount(), 3);
        QVERIFY(first->parentNode() == nullptr);
        QVERIFY(second->parentNode() == nullptr);
        QVERIFY(late->parentNode() == nullptr);
        QVERIFY(!tree.isNodeHidden(first));
        QVERIFY(tree.isNodeHidden(second));
        QVERIFY(tree.isNodeHidden(late));
        QCOMPARE(tree.currentItem(), channel);
        QCOMPARE(resets.count(), 0);

        // Selecting an account heading before returning to a singleton
        // must not dereference that heading after its deletion.
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        tree.setCurrentItem(tree.topLevelItem(0));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QVERIFY(tree.currentItem() == nullptr);

        // A selection in an account excluded by the next View is cleared.
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        tree.setCurrentItem(secondChannel);
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QVERIFY(tree.currentItem() == nullptr);
        QCOMPARE(resets.count(), 0);
    }

    void contextMenusUseOwningAccountWithCollidingIds()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& second = *secondSession;
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QVERIFY(tree.registerAccount(secondAccount));

        const QString channelId = QStringLiteral("shared-channel");
        auto& firstStorage = firstSession->getStorage();
        auto& secondStorage = second.getStorage();
        firstStorage.addUser(QJsonObject{{"id", "self"}, {"username", "first"}}, true);
        secondStorage.addUser(QJsonObject{{"id", "self"}, {"username", "second"}}, true);
        secondStorage.addUser(QJsonObject{{"id", "peer"}, {"username", "peer"}});
        QVERIFY(firstStorage.addGroupChannel(QJsonObject{{"id", channelId}, {"type", "G"}}));
        QVERIFY(secondStorage.addDirectChannel(
            QJsonObject{{"id", channelId}, {"type", "D"}, {"name", "self__peer"}}));

        const auto addChannel = [&](const QString& accountId) {
            auto* row = new SidebarTreeNode;
            row->setData(SidebarItem::KindRole, int(SidebarItem::Channel));
            row->setData(SidebarItem::IdRole, channelId);
            row->setData(SidebarItem::AccountIdRole, accountId);
            tree.addTopLevelItem(row);
            return QPersistentModelIndex(tree.indexFromItem(row));
        };
        const auto firstRow = addChannel(firstAccount.id());
        const auto secondRow = addChannel(secondAccount.id());

        // Exercise the real menu instead of overriding a legacy item method.
        const auto actionsFor = [&](const QPersistentModelIndex& index) {
            QStringList actions;
            QTimer closeMenu;
            closeMenu.setSingleShot(true);
            QObject::connect(&closeMenu, &QTimer::timeout, &tree, [&] {
                if (auto* menu = tree.findChild<QMenu*>(QStringLiteral("conversationActionsMenu"))) {
                    for (auto* action : menu->actions())
                        actions.append(action->objectName());
                    menu->close();
                }
            });
            closeMenu.start(0);
            if (auto* row = tree.itemFromIndex(index))
                tree.showConversationContextMenu(*row, {});
            closeMenu.stop();
            return actions;
        };
        const auto secondActions = actionsFor(secondRow);
        QVERIFY(secondActions.contains(QStringLiteral("viewConversationProfileAction")));
        QVERIFY(!secondActions.contains(QStringLiteral("convertGroupMessageAction")));
        const auto firstActions = actionsFor(firstRow);
        QVERIFY(firstActions.contains(QStringLiteral("convertGroupMessageAction")));
        QVERIFY(!firstActions.contains(QStringLiteral("viewConversationProfileAction")));

        tree.unregisterAccountBackend(QStringLiteral("b"), &second);
        QVERIFY(secondRow.isValid());
        QVERIFY(actionsFor(secondRow).isEmpty());
    }

    void channelSourcesRetainAccountSignalsButRetireSessionConnections()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(first);
        auto secondSession = AccountTestSession::create(second);
        SidebarChannelSources sources;
        SidebarTreeModel model;
        sources.bindActivity(model);
        const QString channelId = QStringLiteral("same-id");
        const auto appendChannel = [&](const QString& accountId) {
            auto* row = new SidebarTreeNode;
            row->setData(SidebarItem::KindRole, SidebarItem::Channel);
            row->setData(SidebarItem::AccountIdRole, accountId);
            row->setData(SidebarItem::IdRole, channelId);
            model.rootNode()->addChild(row);
            return row;
        };
        auto* rowA = appendChannel(first.id());
        auto* rowB = appendChannel(second.id());
        QVERIFY(sources.attach(first, *firstSession));
        QVERIFY(sources.attach(second, *secondSession));
        QVERIFY(sources.attach(first, *firstSession));
        QSignalSpy muted(&sources, &SidebarChannelSources::channelMutedChanged);
        QSignalSpy ready(&sources, &SidebarChannelSources::catalogReady);
        emit first.conversations().channelMutedChanged(channelId, true);
        emit second.conversations().channelMutedChanged(channelId, false);
        QCOMPARE(muted.count(), 2);
        QCOMPARE(muted.at(0).at(0).toString(), first.id());
        QCOMPARE(muted.at(1).at(0).toString(), second.id());
        QVERIFY(rowA->data(SidebarItem::MutedRole).toBool());
        QVERIFY(!rowB->data(SidebarItem::MutedRole).toBool());
        emit second.conversations().channelMentionedChanged(channelId, true);
        QVERIFY(!rowA->data(SidebarItem::MentionedRole).toBool());
        QVERIFY(rowB->data(SidebarItem::MentionedRole).toBool());
        emit firstSession->onAllTeamChannelsPopulated();
        QCOMPARE(ready.count(), 1);

        sources.detach(first.id(), true);
        QVERIFY(sources.contains(first.id()));
        QVERIFY(!sources.backend(first.id()));
        emit firstSession->onAllTeamChannelsPopulated();
        QCOMPARE(ready.count(), 1);
        emit first.conversations().channelMutedChanged(channelId, false);
        QCOMPARE(muted.count(), 3);
        QVERIFY(!rowA->data(SidebarItem::MutedRole).toBool());
        QVERIFY(sources.attach(first, *firstSession));
        emit firstSession->onAllTeamChannelsPopulated();
        QCOMPARE(ready.count(), 2);
        emit first.conversations().channelMutedChanged(channelId, true);
        QCOMPARE(muted.count(), 4);

        sources.detach(first.id(), false);
        QVERIFY(!sources.contains(first.id()));
        emit firstSession->onAllTeamChannelsPopulated();
        emit first.conversations().channelMutedChanged(channelId, false);
        QCOMPARE(ready.count(), 2);
        QCOMPARE(muted.count(), 4);
        QVERIFY(rowA->data(SidebarItem::MutedRole).toBool());
        emit second.conversations().channelMutedChanged(channelId, true);
        QCOMPARE(muted.count(), 5);
        QVERIFY(rowB->data(SidebarItem::MutedRole).toBool());
    }

    void watchedQueueAccountRetainsOfflineUserSubscriptions()
    {
        AccountManager manager;
        auto& owner = AccountTestSession::createAccount(manager, QStringLiteral("queue"));
        auto* user = owner.storage()->addUser({{"id", "peer"}, {"username", "peer"}});
        QVERIFY(user);
        SidebarChannelSources source;
        QVERIFY(source.watchAccount(owner));
        QVERIFY(source.watchAccount(owner));
        QVERIFY(!source.backend(owner.id()));
        QVERIFY(source.observeUser(owner.id(), *user));
        QVERIFY(!source.observeUser(owner.id(), *user));
        QSignalSpy visuals(&source, &SidebarChannelSources::userPresenceChanged);
        emit user->onStatusChanged();
        QCOMPARE(visuals.count(), 1);
        source.detach(owner.id(), false);
        emit user->onStatusChanged();
        QCOMPARE(visuals.count(), 1);
    }

    void directRefreshKeepsFavoritesAndLeavesChannelRowsAlone()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("account-a"));
        auto session = AccountTestSession::create(account);
        auto& storage = *account.storage();
        QVERIFY(storage.addUser({{"id", "self"}, {"username", "self"}}, true));
        auto* team = storage.addTeam({{"id", "team"}, {"display_name", "Team A"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {{"id", "channel"}, {"type", "O"},
            {"team_id", team->id}, {"display_name", "Channel A"}});
        auto* pinned = storage.addGroupChannel({{"id", "pinned"}, {"type", "G"}, {"display_name", "Group A"}});
        auto* other = storage.addGroupChannel({{"id", "other"}, {"type", "G"}, {"display_name", "Group B"}});
        QVERIFY(channel && pinned && other);
        SidebarTeamState state;
        const auto add = [&](const QString& type, const QStringList& ids) {
            SidebarCategory category;
            category.teamId = team->id;
            category.id = category.type = type;
            category.channelIds = ids;
            state.categories.insert(type, category);
            state.order.append(type);
        };
        add(QStringLiteral("direct_messages"), {pinned->id, other->id});
        add(QStringLiteral("channels"), {channel->id});
        add(QStringLiteral("favorites"), {pinned->id});
        auto& sidebar = account.conversations();
        sidebar.applyLocalTeamState(team->id, state);
        SidebarChannelSources sources;
        SidebarTreeModel model;
        sources.bindActivity(model);
        QVERIFY(sources.attach(account, *session));
        auto* teamRow = ensureSidebarTeam(model, account.id(), team->id, team->display_name).first;
        QVERIFY(teamRow);
        sources.reconcileTeam(account.id(), *teamRow, state, false, nullptr, {});
        const SidebarTreeModel::ScopedId ordinaryKey{account.id(), channel->id};
        const SidebarTreeModel::ScopedId pinnedKey{account.id(), pinned->id};
        const SidebarTreeModel::ScopedId directKey{account.id(), other->id};
        QCOMPARE(model.channelRows().value(ordinaryKey).size(), 1);
        QCOMPARE(model.channelRows().value(directKey).size(), 1);
        const QPersistentModelIndex direct(model.indexForNode(model.channelRows().value(directKey).first()));
        channel->display_name = QStringLiteral("Pending rename");
        other->display_name = QStringLiteral("Updated group");
        sources.reconcileDirectCategories(account.id(), model, nullptr);
        QCOMPARE(model.channelRows().value(pinnedKey).size(), 1);
        QCOMPARE(model.channelRows().value(ordinaryKey).first()->text(), QStringLiteral("Channel A"));
        QCOMPARE(direct.data().toString(), other->display_name);
        sidebar.applyServerPostUnread(other->id, {{"channel_id", other->id}});
        QVERIFY(direct.data(SidebarItem::UnreadRole).toBool());
        sidebar.markChannelViewedLocally(*other);
        QVERIFY(direct.isValid() && !direct.data(SidebarItem::UnreadRole).toBool());
    }

    void accountSourcesReconcileCanonicalStorageWithoutAWidget()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto session = AccountTestSession::create(account);
        auto& storage = *account.storage();
        storage.addUser({{"id", "self"}, {"username", "self"}}, true);
        auto* channel = storage.addOwnChannel({
            {"id", "group"}, {"type", "G"}, {"display_name", "Group"}});
        QVERIFY(channel);
        SidebarChannelSources sources;
        SidebarTreeModel model;
        sources.bindActivity(model);
        QVERIFY(sources.attach(account, *session));

        auto* team = model.rootNode()->appendChild();
        team->setData(SidebarItem::KindRole, SidebarItem::Team);
        team->setData(SidebarItem::AccountIdRole, account.id());
        team->setData(SidebarItem::IdRole, QStringLiteral("team"));
        team->setData(SidebarItem::TeamIdRole, QStringLiteral("team"));
        SidebarCategory category;
        category.id = QStringLiteral("custom");
        category.type = QStringLiteral("custom");
        category.teamId = QStringLiteral("team");
        category.channelIds = QStringList{channel->id};
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        account.conversations().applyLocalTeamState(category.teamId, state);
        sources.reconcileTeam(account.id(), *team, state, false, nullptr, {});
        const SidebarTreeModel::ScopedId key{account.id(), channel->id};
        QCOMPARE(model.channelRows().value(key).size(), 1);
        auto* row = model.channelRows().value(key).first();
        QCOMPARE(row->text(), channel->display_name);
        const QPersistentModelIndex retained(model.indexForNode(row));
        QVERIFY(sources.reconcileTeam(account.id(), *team, state, false, nullptr, {}).created.isEmpty());
        QCOMPARE(model.node(retained), row);

        auto* duplicate = addObservedChannel(sources, account, category.teamId, *model.rootNode(), *channel);
        QVERIFY(duplicate);
        QSignalSpy updates(&sources, &SidebarChannelSources::channelChanged);
        channel->display_name = QStringLiteral("Renamed group");
        emit channel->onUpdated();
        QCOMPARE(updates.count(), 1);
        QCOMPARE(updates.first().at(0).toString(), account.id());
        QCOMPARE(retained.data(Qt::DisplayRole).toString(), channel->display_name);
        QCOMPARE(duplicate->text(), channel->display_name);
        QCOMPARE(model.node(retained), row);
        delete duplicate;

        // Presence and Personal are semantic data, not decoration side effects.
        auto* peer = storage.addUser({{"id", "peer"}, {"username", "peer"}});
        QVERIFY(peer);
        auto* dm = storage.addDirectChannel({{"id", "dm"}, {"name", "self__peer"}, {"type", "D"}});
        QVERIFY(dm);
        auto* dmRow = addObservedChannel(sources, account, category.teamId, *model.rootNode(), *dm);
        auto* dmDuplicate = addObservedChannel(sources, account, category.teamId, *model.rootNode(), *dm);
        QVERIFY(dmRow && dmDuplicate);
        peer->status = QStringLiteral("away");
        emit peer->onStatusChanged();
        QCOMPARE(dmRow->data(SidebarItem::PresenceRole).toString(), peer->status);
        QCOMPARE(dmDuplicate->data(SidebarItem::PresenceRole).toString(), peer->status);
        QCOMPARE(dmRow->data(SidebarItem::UserIdRole).toString(), peer->id);
        QCOMPARE(dmRow->data(SidebarItem::ChannelIdRole).toString(), dm->id);
        peer->props.customStatus.emoji = QStringLiteral(":coffee:");
        peer->props.customStatus.text = QStringLiteral("Coffee break");
        emit peer->onCustomStatusChanged();
        QCOMPARE(dmRow->data(SidebarItem::CustomStatusNameRole).toString(), QStringLiteral("coffee"));
        QCOMPARE(dmDuplicate->data(SidebarItem::CustomStatusTextRole).toString(), QStringLiteral("Coffee break"));
        QSignalSpy presence(&sources, &SidebarChannelSources::userPresenceChanged);
        emit peer->onAvatarChanged();
        QCOMPARE(presence.count(), 0);
        auto* personal = sidebarPersonalRow(*team);
        QVERIFY(personal);
        QCOMPARE(personal->data(SidebarItem::UserIdRole).toString(), storage.loginUser->id);
        storage.loginUser->status = QStringLiteral("dnd");
        emit storage.loginUser->onStatusChanged();
        QCOMPARE(personal->data(SidebarItem::PresenceRole).toString(), storage.loginUser->status);
        auto* selfDm = storage.addDirectChannel({{"id", "personal"}, {"name", "self__self"}, {"type", "D"}});
        QVERIFY(selfDm);
        // Storage admission itself is silent; Backend publishes this event.
        emit storage.directChannels.onNewChannel(*selfDm);
        QCOMPARE(personal->data(SidebarItem::ChannelIdRole).toString(), selfDm->id);
        sources.detach(account.id(), true);
        peer->status = QStringLiteral("offline");
        emit peer->onStatusChanged();
        QCOMPARE(dmRow->data(SidebarItem::PresenceRole).toString(), peer->status);
        delete dmRow;
        delete dmDuplicate;
        category.channelIds.clear();
        state.categories[category.id] = category;
        sources.reconcileTeam(account.id(), *team, state, false, nullptr, {});
        QVERIFY(!retained.isValid());
        QVERIFY(!model.channelRows().contains(key));
    }

    void sidebarEventsAffectOnlyTheirOriginatingAccount()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        ChannelTree tree;
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        auto* a = new SidebarTreeNode;
        auto* b = new SidebarTreeNode;
        for (const auto& entry : {qMakePair(static_cast<SidebarTreeNode*>(a), QStringLiteral("a")),
                                  qMakePair(static_cast<SidebarTreeNode*>(b), QStringLiteral("b"))}) {
            entry.first->setData(SidebarItem::KindRole, int(SidebarItem::Channel));
            entry.first->setData(SidebarItem::IdRole, QStringLiteral("shared-remote-id"));
            entry.first->setData(SidebarItem::AccountIdRole, entry.second);
            tree.addTopLevelItem(entry.first);
        }

        auto& firstSidebar = firstAccount.conversations();
        auto& secondSidebar = secondAccount.conversations();
        emit secondSidebar.channelMutedChanged(QStringLiteral("shared-remote-id"), true);
        QVERIFY(!a->data(SidebarItem::MutedRole).toBool());
        QVERIFY(b->data(SidebarItem::MutedRole).toBool());

        emit firstSidebar.channelMentionedChanged(QStringLiteral("shared-remote-id"), true);
        QVERIFY(a->data(SidebarItem::MentionedRole).toBool());
        QVERIFY(!b->data(SidebarItem::MentionedRole).toBool());

        emit secondSidebar.channelMutedChanged(QStringLiteral("shared-remote-id"), false);
        QVERIFY(!a->data(SidebarItem::MutedRole).toBool());
        QVERIFY(!b->data(SidebarItem::MutedRole).toBool());
    }

    void accountRootsSynchronizeLoadedTeamsWithoutExtraModel()
    {
        AccountManager manager;
        auto& aAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& bAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto aSession = AccountTestSession::create(aAccount);
        auto bSession = AccountTestSession::create(bAccount);
        Backend& a = *aSession;
        Backend& b = *bSession;
        auto* teamA = a.getStorage().addTeam({
            {QStringLiteral("id"), QStringLiteral("same-team")},
            {QStringLiteral("display_name"), QStringLiteral("Alpha")}});
        auto* teamB = b.getStorage().addTeam({
            {QStringLiteral("id"), QStringLiteral("same-team")},
            {QStringLiteral("display_name"), QStringLiteral("Beta")}});
        QVERIFY(teamA);
        QVERIFY(teamB);
        ChannelTree tree;
        QAbstractItemModel* const originalModel = tree.model();
        QSignalSpy resets(originalModel, &QAbstractItemModel::modelReset);
        QVERIFY(tree.registerAccount(aAccount));
        QVERIFY(tree.registerAccount(bAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(tree.topLevelItemCount(), 3); // two accounts + shared DM/GM
        QCOMPARE(tree.topLevelItem(2)->data(SidebarItem::KindRole).toInt(),
                 int(SidebarItem::SharedConversations));
        QCOMPARE(tree.topLevelItem(0)->childCount(), 1);
        QCOMPARE(tree.topLevelItem(1)->childCount(), 1);
        SidebarTreeNode* const oldA = tree.topLevelItem(0)->childNode(0);
        SidebarTreeNode* const oldB = tree.topLevelItem(1)->childNode(0);
        teamA->display_name = QStringLiteral("Renamed Alpha");
        emit a.onAllTeamChannelsPopulated();
        QCOMPARE(tree.topLevelItem(0)->childNode(0), oldA);
        QCOMPARE(tree.topLevelItem(1)->childNode(0), oldB);
        QCOMPARE(oldA->text(), QStringLiteral("Renamed Alpha"));
        QCOMPARE(oldB->text(), QStringLiteral("Beta"));
        QCOMPARE(tree.model(), originalModel);
        QCOMPARE(resets.count(), 0);
    }

    void removedTeamIsDetachedBeforeItemDestruction()
    {
        AccountManager manager;
        auto& aAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& bAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto aSession = AccountTestSession::create(aAccount);
        auto bSession = AccountTestSession::create(bAccount);
        Backend& a = *aSession;
        Backend& b = *bSession;
        const QString accountA = QStringLiteral("a");
        const QString accountB = QStringLiteral("b");
        const QString teamId = QStringLiteral("same-team");
        QVERIFY(a.getStorage().addTeam({
            {QStringLiteral("id"), teamId},
            {QStringLiteral("display_name"), QStringLiteral("Alpha")}}));
        QVERIFY(b.getStorage().addTeam({
            {QStringLiteral("id"), teamId},
            {QStringLiteral("display_name"), QStringLiteral("Beta")}}));
        ChannelTree tree;
        auto* const model = tree.model();
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QVERIFY(tree.registerAccount(aAccount));
        QVERIFY(tree.registerAccount(bAccount));
        QVERIFY(tree.setVisibleAccountRoots({accountA, accountB}));
        auto* const rootA = tree.topLevelItem(0);
        auto* const rootB = tree.topLevelItem(1);
        QCOMPARE(rootA->childCount(), 1);
        QCOMPARE(rootB->childCount(), 1);
        auto* const oldA = rootA->childNode(0);
        auto* const oldB = rootB->childNode(0);
        const QPersistentModelIndex oldIndex(tree.indexFromItem(oldA));
        QVERIFY(oldIndex.isValid());
        bool removedWhileAlive = false;
        bool currentClearedBeforeRemoval = false;
        const auto removalConnection = connect(
            model, &QAbstractItemModel::rowsAboutToBeRemoved, &tree,
            [&](const QModelIndex& parent, int first, int last) {
                if (parent.data(SidebarItem::AccountIdRole).toString() == accountA
                    && oldIndex.parent() == parent && oldIndex.row() >= first
                    && oldIndex.row() <= last) {
                    removedWhileAlive = oldIndex.isValid()
                        && oldIndex.data(SidebarItem::KindRole).toInt() == SidebarItem::Team
                        && tree.itemFromIndex(oldIndex) == oldA;
                    currentClearedBeforeRemoval = !tree.currentIndex().isValid();
                }
            });
        tree.setCurrentItem(oldA);
        a.getStorage().eraseTeam(teamId);
        emit a.onAllTeamChannelsPopulated();
        disconnect(removalConnection);
        QVERIFY(removedWhileAlive);
        QVERIFY(currentClearedBeforeRemoval);
        QVERIFY(!oldIndex.isValid());
        QCOMPARE(rootA->childCount(), 0);
        QCOMPARE(rootB->childCount(), 1);
        QCOMPARE(rootB->childNode(0), oldB);
        QCOMPARE(tree.model(), model);
        QCOMPARE(resets.count(), 0);
    }

    void mergedViewReusesOriginalTreeAndRoutesByAccount()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        auto setup = [](Backend& backend, const QString& title) {
            auto& storage = backend.getStorage();
            storage.addUser({{QStringLiteral("id"), QStringLiteral("self")},
                             {QStringLiteral("username"), QStringLiteral("self")}}, true);
            auto* team = storage.addTeam({
                {QStringLiteral("id"), QStringLiteral("shared-team")},
                {QStringLiteral("display_name"), title}});
            QVERIFY(team);
            QVERIFY(storage.addOwnChannel({
                {QStringLiteral("id"), QStringLiteral("same-channel")},
                {QStringLiteral("team_id"), team->id},
                {QStringLiteral("type"), QStringLiteral("O")},
                {QStringLiteral("display_name"), title + QStringLiteral(" Channel")}}));
        };
        setup(first, QStringLiteral("Alpha"));
        setup(second, QStringLiteral("Beta"));

        ChannelTree tree;
        QAbstractItemModel* const originalModel = tree.model();
        QSignalSpy resets(originalModel, &QAbstractItemModel::modelReset);
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        QVERIFY(tree.setVisibleAccountRoots(
            {QStringLiteral("a"), QStringLiteral("b")}));

        auto* firstTeam = first.getStorage().getTeamById(QStringLiteral("shared-team"));
        auto* secondTeam = second.getStorage().getTeamById(QStringLiteral("shared-team"));
        QVERIFY(firstTeam);
        QVERIFY(secondTeam);
        tree.addTeam(first, *firstTeam);
        tree.addTeam(second, *secondTeam);
        QCOMPARE(tree.topLevelItem(0)->childCount(), 1);
        QCOMPARE(tree.topLevelItem(1)->childCount(), 1);
        auto* firstRow = tree.topLevelItem(0)->childNode(0);
        auto* secondRow = tree.topLevelItem(1)->childNode(0);
        QVERIFY(firstRow != secondRow);

        // A repeated team snapshot updates the existing node in place.
        firstTeam->display_name = QStringLiteral("Renamed Alpha");
        tree.addTeam(first, *firstTeam);
        tree.addTeam(second, *secondTeam);
        QCOMPARE(tree.topLevelItem(0)->childCount(), 1);
        QCOMPARE(tree.topLevelItem(1)->childCount(), 1);
        QCOMPARE(tree.topLevelItem(0)->childNode(0), firstRow);
        QCOMPARE(tree.topLevelItem(1)->childNode(0), secondRow);
        QCOMPARE(firstRow->text(), QStringLiteral("Renamed Alpha"));

        // The same remote channel ID must resolve through the account in
        // the original ChannelTree, without creating another chat widget.
        auto addChannelRow = [&tree](SidebarTreeNode* parent, const QString& account) {
            auto* row = addRow(parent, SidebarItem::Channel,
                               QStringLiteral("same-channel"));
            row->setData(SidebarItem::AccountIdRole, account);
            return row;
        };
        auto* a = addChannelRow(firstRow, QStringLiteral("a"));
        auto* b = addChannelRow(secondRow, QStringLiteral("b"));
        QSignalSpy opened(&tree, &ChannelTree::conversationOpenRequested);
        QVERIFY(!tree.openChannelForAccount(QStringLiteral("missing"), QStringLiteral("b")));
        QVERIFY(!tree.openChannelForAccount(QStringLiteral("same-channel"), QStringLiteral("missing")));
        QVERIFY(!tree.openChannelForAccount(QStringLiteral("same-channel"), {}));
        QCOMPARE(opened.count(), 0);
        QVERIFY(tree.openChannelForAccount(QStringLiteral("same-channel"), QStringLiteral("b")));
        QCOMPARE(tree.currentItem(), b);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.takeFirst(),
                 (QList<QVariant>{QStringLiteral("b"),
                                  QStringLiteral("same-channel")}));
        tree.openChannelForAccount(QStringLiteral("same-channel"), QStringLiteral("a"));
        QCOMPARE(tree.currentItem(), a);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.takeFirst(),
                 (QList<QVariant>{QStringLiteral("a"),
                                  QStringLiteral("same-channel")}));

        // The first match is inside a collapsed branch. Never fall through to B.
        tree.setNodeExpanded(firstRow, false);
        a->setData(SidebarItem::IdRole, QStringLiteral("missing"));
        QVERIFY(!tree.stepConversation(1, false, true));
        QCOMPARE(opened.count(), 0);
        QVERIFY(!tree.isNodeExpanded(firstRow));
        a->setData(SidebarItem::IdRole, QStringLiteral("same-channel"));
        QVERIFY(tree.stepConversation(1, false, true));
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toString(), QStringLiteral("a"));
        QVERIFY(!tree.isNodeExpanded(firstRow));
        QCOMPARE(tree.model(), originalModel);
        QCOMPARE(resets.count(), 0);
    }

    void mergedVirtualDestinationsRetainTheirOwningAccount()
    {
        AccountManager manager;
        auto& aAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& bAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto aSession = AccountTestSession::create(aAccount);
        auto bSession = AccountTestSession::create(bAccount);
        QVERIFY(aAccount.storage()->addUser({{"id", "self"}, {"username", "self"}}, true));
        QVERIFY(bAccount.storage()->addUser({{"id", "self"}, {"username", "self"}}, true));
        ChannelTree tree;
        QVERIFY(tree.registerAccount(aAccount));
        QVERIFY(tree.registerAccount(bAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        auto* team = addRow(tree.topLevelItem(1), SidebarItem::Team,
                            QStringLiteral("team-b"));
        team->setData(SidebarItem::AccountIdRole, QStringLiteral("b"));
        auto* saved = addRow(team, SidebarItem::VirtualDestination,
                             QStringLiteral("saved"));
        saved->setData(SidebarItem::AccountIdRole, QStringLiteral("b"));
        saved->setData(SidebarItem::TeamIdRole, QStringLiteral("team-b"));
        saved->setData(SidebarItem::DestinationRole,
                       int(SidebarItem::SavedDestination));
        QSignalSpy shared(&tree, &ChannelTree::virtualDestinationRequestedForAccount);
        tree.setCurrentItem(saved);
        QCOMPARE(shared.count(), 1);
        QCOMPARE(shared.at(0).at(0).toString(), QStringLiteral("b"));
        QCOMPARE(shared.at(0).at(1).toInt(), int(SidebarItem::SavedDestination));
        QCOMPARE(shared.at(0).at(2).toString(), QStringLiteral("team-b"));
    }

    void favoriteStaysSelectedDuringConversationMenuRefresh()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto a = AccountTestSession::create(first);
        auto b = AccountTestSession::create(second);
        const QString id = QStringLiteral("same-dm");
        for (auto* backend : {&*a, &*b}) {
            auto& storage = backend->getStorage();
            storage.addUser({{"id", "self"}, {"username", "self"}}, true);
            storage.addUser({{"id", "peer"}, {"username", "peer"}});
            QVERIFY(storage.addDirectChannel({{"id", id}, {"name", "self__peer"}, {"type", "D"}}));
        }
        auto* team = first.storage()->addTeam({{"id", "team"}, {"display_name", "Team"}});
        auto* other = first.storage()->addTeam({{"id", "other"}, {"display_name", "Other"}});
        QVERIFY(team && other);
        ChannelTree tree;
        QVERIFY(tree.registerAccount(first));
        QVERIFY(tree.registerAccount(second));
        QVERIFY(tree.setVisibleAccountRoots({first.id(), second.id()}));
        tree.addTeam(*a, *team);
        tree.addTeam(*a, *other);
        QVERIFY(tree.setSelectedTeamForAccount(first.id(), team->id));
        SidebarCategory favorite;
        favorite.type = favorite.id = QStringLiteral("favorites");
        favorite.teamId = team->id;
        favorite.channelIds.append(id);
        SidebarTeamState state;
        state.categories.insert(favorite.id, favorite);
        state.order.append(favorite.id);
        first.conversations().applyLocalTeamState(team->id, state);
        auto* shared = tree.topLevelItem(2);
        QCOMPARE(shared->childCount(), 1);
        QCOMPARE(shared->childNode(0)->data(SidebarItem::AccountIdRole).toString(), second.id());
        const SidebarTreeModel::ScopedId key{first.id(), id};
        const auto& rows = tree.sidebarModel()->channelRows();
        QCOMPARE(rows.value(key).size(), 1);
        auto* row = rows.value(key).front();
        tree.resize(300, 120);
        tree.show();
        tree.selectChannelForAccount(id, first.id());
        QCOMPARE(tree.currentItem(), row);
        QCoreApplication::processEvents();
        const int offset = tree.verticalScrollBar()->value();
        QSignalSpy opened(&tree, &ChannelTree::conversationOpenRequested);
        bool refreshed = false;
        QTimer::singleShot(0, &tree, [&] {
            auto* menu = tree.findChild<QMenu*>(QStringLiteral("conversationActionsMenu"));
            if (!menu) return;
            emit first.conversations().channelActivityChanged(id);
            tree.selectChannelForAccount(id, first.id());
            refreshed = true;
            menu->close();
        });
        tree.showConversationContextMenu(*row, QPoint(30, 30));
        QVERIFY(refreshed);
        QCOMPARE(tree.currentItem(), row);
        QCOMPARE(tree.verticalScrollBar()->value(), offset);
        auto& rules = first.conversations();
        const auto previous = rules.notificationRule(id, false);
        const auto restore = qScopeGuard([&] { rules.setNotificationRule(id, false, previous); });
        rules.setNotificationRule(id, false, {});
        const auto clickSound = [&](int mode) {
            QString label;
            int activations = 0;
            QTimer click;
            click.setSingleShot(true);
            connect(&click, &QTimer::timeout, &tree, [&] {
                auto* menu = tree.findChild<QMenu*>(QStringLiteral("conversationActionsMenu"));
                if (!menu) return;
                auto* sound = menu->findChild<QAction*>(QStringLiteral("notificationMode%1").arg(mode));
                auto* submenu = sound ? qobject_cast<QMenu*>(sound->parent()) : nullptr;
                if (submenu && sound->isEnabled()) {
                    // Enter through the parent so Qt tracks the actual submenu
                    // and sees the pointer move away from its popup position.
                    auto* parentAction = submenu->menuAction();
                    QTest::mouseMove(menu, menu->actionGeometry(parentAction).center());
                    menu->setActiveAction(parentAction);
                    const auto point = submenu->actionGeometry(sound).center();
                    QTest::mouseMove(submenu, point);
                    label = sound->text();
                    QSignalSpy triggered(sound, &QAction::triggered);
                    QTest::mouseClick(submenu, Qt::LeftButton, Qt::NoModifier, point);
                    activations = triggered.count();
                    submenu->close();
                }
                menu->close();
            });
            click.start(0);
            tree.showConversationContextMenu(*row, QPoint(30, 30));
            return activations == 1 ? label
                : QStringLiteral("Unexpected activation count: %1").arg(activations);
        };
        QCOMPARE(clickSound(3), NotificationExceptions::modeLabel(NotificationExceptions::Mode::Silent));
        QVERIFY(rules.effectiveNotifications(id).silent());
        QVERIFY(!second.conversations().effectiveNotifications(id).silent());
        QCOMPARE(clickSound(0), NotificationExceptions::modeLabel(NotificationExceptions::Mode::Inherit));
        QVERIFY(!rules.effectiveNotifications(id).silent());
        QCOMPARE(rows.value(key).size(), 1);
        QCOMPARE(opened.count(), 0);
        QVERIFY(tree.setSelectedTeamForAccount(first.id(), other->id));
        QCOMPARE(shared->childCount(), 2);
        QVERIFY(tree.setSelectedTeamForAccount(first.id(), team->id));
        QCOMPARE(shared->childCount(), 1);
    }

    void mergedConversationsReuseChannelTreeRowsAndViewLocalSorting()
    {
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& first = *firstSession;
        Backend& second = *secondSession;
        auto prepare = [](Backend& backend, const QString& title, int at) {
            auto& storage = backend.getStorage();
            storage.addUser({{QStringLiteral("id"), QStringLiteral("self")},
                             {QStringLiteral("username"), QStringLiteral("self")}}, true);
            QVERIFY(storage.addOwnChannel({
                {QStringLiteral("id"), QStringLiteral("same-dm")},
                {QStringLiteral("type"), QStringLiteral("G")},
                {QStringLiteral("display_name"), title},
                {QStringLiteral("last_post_at"), at}}));
        };
        prepare(first, QStringLiteral("Zebra"), 300);
        prepare(second, QStringLiteral("Alpha"), 100);
        ChannelTree tree;
        auto* const model = tree.model();
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QVERIFY(tree.registerAccount(firstAccount));
        QVERIFY(tree.registerAccount(secondAccount));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(tree.topLevelItemCount(), 3);
        SidebarTreeNode* root = tree.topLevelItem(2);
        QCOMPARE(root->data(SidebarItem::KindRole).toInt(),
                 int(SidebarItem::SharedConversations));
        QCOMPARE(root->childCount(), 2);
        SidebarTreeNode* zebra = root->childNode(0);
        SidebarTreeNode* alpha = root->childNode(1);
        QCOMPARE(zebra->data(SidebarItem::AccountIdRole).toString(),
                 QStringLiteral("a"));
        QCOMPARE(alpha->data(SidebarItem::AccountIdRole).toString(),
                 QStringLiteral("b"));
        QCOMPARE(zebra->data(SidebarItem::IdRole),
                 alpha->data(SidebarItem::IdRole));
        QVERIFY(tree.setMergedConversationSorting(QStringLiteral("alpha")));
        QCOMPARE(root->childNode(0), alpha);
        QCOMPARE(root->childNode(1), zebra);
        QVERIFY(!tree.setMergedConversationSorting(QStringLiteral("invalid")));
        QSignalSpy opened(&tree, &ChannelTree::conversationOpenRequested);
        tree.openChannelForAccount(QStringLiteral("same-dm"), QStringLiteral("b"));
        QCOMPARE(tree.currentItem(), alpha);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.takeFirst().at(0).toString(), QStringLiteral("b"));
        // Cached account-wide search affects the same rows, without a second
        // QAbstractItemModel or a modelReset. Restore the other account later.
        firstAccount.conversations().setConversationSearchTerm(
            QStringLiteral("Zebra"));
        secondAccount.conversations().setConversationSearchTerm(
            QStringLiteral("Zebra"));
        QCOMPARE(root->childCount(), 1);
        QCOMPARE(root->childNode(0), zebra);
        tree.sidebarDragActive = true;
        secondAccount.conversations().setConversationSearchTerm({});
        QCOMPARE(root->childCount(), 1);
        QVERIFY(tree.deferredChanges.mergedRefresh);
        tree.sidebarDragActive = false;
        tree.flushDeferredSidebarReconciles();
        QVERIFY(!tree.deferredChanges.mergedRefresh);
        QCOMPARE(root->childCount(), 2);
        QCOMPARE(root->childNode(1), zebra);

        // A catalog event during drag must not add/reparent team rows yet.
        tree.sidebarDragActive = true;
        auto* team = first.getStorage().addTeam({{"id", "new-team"}, {"display_name", "New team"}});
        QVERIFY(team);
        tree.synchronizeAccountSidebar(QStringLiteral("a"));
        QVERIFY(!tree.sidebarModel()->teamRows().contains({QStringLiteral("a"), QStringLiteral("new-team")}));
        tree.sidebarDragActive = false;
        tree.flushDeferredSidebarReconciles();
        const auto teamKey = SidebarTreeModel::ScopedId{QStringLiteral("a"), QStringLiteral("new-team")};
        QVERIFY(tree.sidebarModel()->teamRows().contains(teamKey));

        // Leave is emitted before storage erasure. It must remove the row even
        // if the session has gone offline by the time the drag finishes.
        tree.sidebarDragActive = true;
        auto* channel = second.getStorage().getChannelById(QStringLiteral("same-dm"));
        QVERIFY(channel);
        const QPersistentModelIndex retired(tree.indexFromItem(root->childNode(0)));
        emit channel->onLeave();
        second.getStorage().eraseChannel(*channel);
        tree.unregisterAccountBackend(QStringLiteral("b"), &second, true);
        QCOMPARE(root->childCount(), 2);
        tree.sidebarDragActive = false;
        tree.flushDeferredSidebarReconciles();
        QCOMPARE(root->childCount(), 1);
        QVERIFY(!retired.isValid());
        QCOMPARE(root->childNode(0), zebra);
        // Remove the test-only team before restoring the original single view.
        emit team->onLeave();
        first.getStorage().eraseTeam(QStringLiteral("new-team"));
        QVERIFY(!tree.sidebarModel()->teamRows().contains(teamKey));
        QVERIFY(tree.setVisibleAccountRoots({QStringLiteral("a")}));
        QCOMPARE(tree.topLevelItemCount(), 0);
        QCOMPARE(tree.model(), model);
        QCOMPARE(resets.count(), 0);
    }

};

QTEST_MAIN(ChannelTreeAccountIdentityTest)
#include "ChannelTreeAccountIdentityTest.moc"
