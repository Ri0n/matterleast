#include <QtTest>

#include <QItemSelectionModel>
#include <QJsonObject>
#include <QStackedWidget>
#include <QPushButton>
#include "ui/ThemeIconWidgets.h"
#include <QTextEdit>
#include "post-collection/PostCollectionView.h"

#include "AvatarTestData.h"
#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "channel-tree/ChannelTree.h"
#include "chat-area/ChatArea.h"

using namespace Mattermost;

class ChannelTreeSearchActivationTest : public QObject
{
    Q_OBJECT

private slots:
    void searchFavoriteActionIsInsideEditor()
    {
        // Saving a bookmark requires a registered account in the persisted
        // catalog, not merely a temporary Account with a test session.
        AccountManager accountManager;
        WorkspaceLayout layout;
        const QString accountId = QStringLiteral("favorite-editor");
        const QString profileId = QStringLiteral("profile-a");
        const QString viewId = QStringLiteral("view-a");
        layout.accounts = {{accountId, QStringLiteral("Account A")}};
        layout.profiles = {{profileId, QStringLiteral("Profile A"), {accountId}}};
        layout.views = {{viewId, profileId, QStringLiteral("View A"), {accountId}}};
        layout.activeViewId = viewId;
        QVERIFY(accountManager.load(layout.toJson()));
        auto* account = accountManager.account(accountId);
        QVERIFY(account);
        QVERIFY(account->record());
        PostCollectionView view(*account, PostCollectionView::Mode::Search);
        view.resize(640, 480);
        view.show();
        auto* editor = view.findChild<QTextEdit*>(QStringLiteral("messageSearchEdit"));
        auto* star = view.findChild<QPushButton*>(QStringLiteral("favoriteSearchAction"));
        QVERIFY(editor && star);
        QCOMPARE(star->parentWidget(), static_cast<QWidget*>(editor));
        editor->setPlainText(QStringLiteral("from:user"));
        QTRY_VERIFY(star->isVisible() && star->isEnabled());
        QVERIFY(star->geometry().right() < editor->width());
        QVERIFY(!star->geometry().intersects(editor->viewport()->geometry()));
        QVERIFY(star->geometry().left() > editor->viewport()->geometry().right());
        QVERIFY(qAbs(star->geometry().center().y() - editor->viewport()->geometry().center().y()) <= 1);
        QCOMPARE(star->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/star-outline"));
        QVERIFY(account->saveSearch({}, QStringLiteral("from:user"), QStringLiteral("Example")));
        QCOMPARE(star->property(ThemeIconResourceProperty).toString(), QStringLiteral(":/icons/star-filled"));
        view.resize(440, 480);
        QCoreApplication::processEvents();
        QVERIFY(star->geometry().right() < editor->width());
        QVERIFY(!star->geometry().intersects(editor->viewport()->geometry()));
    }

    void filteredDmAndGmKeepSelectionUntilFilterClears()
    {
        SingleAccountTestSession fixture(QStringLiteral("search"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        Storage& storage = backend.getStorage();
        const QString selfId = QStringLiteral("self-user");
        const QString peerId = QStringLiteral("remote-user");
        BackendUser* self = storage.addUser(QJsonObject {
            {QStringLiteral("id"), selfId},
            {QStringLiteral("username"), QStringLiteral("self")},
        }, true);
        QVERIFY(self);
        BackendUser* peer = storage.addUser(QJsonObject {
            {QStringLiteral("id"), peerId},
            {QStringLiteral("username"), QStringLiteral("searchable-person")},
            {QStringLiteral("first_name"), QStringLiteral("Searchable")},
            {QStringLiteral("last_name"), QStringLiteral("Person")},
        });
        QVERIFY(peer);
        const auto avatar = makeAvatarTestData(Qt::transparent, 4);
        QVERIFY(!avatar.isNull());
        self->avatar = avatar;
        peer->avatar = avatar;

        const QString teamId = QStringLiteral("team-id");
        BackendTeam* team = storage.addTeam(QJsonObject {
            {QStringLiteral("id"), teamId},
            {QStringLiteral("display_name"), QStringLiteral("Test team")},
            {QStringLiteral("name"), QStringLiteral("test-team")},
        });
        QVERIFY(team);
        const QString channelId = QStringLiteral("dm-search-result");
        BackendChannel* channel = storage.addDirectChannel(QJsonObject {
            {QStringLiteral("id"), channelId},
            {QStringLiteral("type"), QStringLiteral("D")},
            {QStringLiteral("name"), selfId + QStringLiteral("__") + peerId},
            {QStringLiteral("create_at"), 1},
        });
        QVERIFY(channel);
        const QString groupId = QStringLiteral("gm-search-result");
        BackendChannel* group = storage.addGroupChannel(QJsonObject {
            {QStringLiteral("id"), groupId},
            {QStringLiteral("type"), QStringLiteral("G")},
            {QStringLiteral("name"), QStringLiteral("searchable-group")},
            {QStringLiteral("display_name"), QStringLiteral("Searchable team group")},
            {QStringLiteral("create_at"), 2},
            {QStringLiteral("last_post_at"), 100},
        });
        QVERIFY(group);

        SidebarCategory dm;
        dm.id = QStringLiteral("dm-category");
        dm.teamId = teamId;
        dm.type = QStringLiteral("direct_messages");
        SidebarTeamState state;
        state.order.append(dm.id);
        state.categories.insert(dm.id, dm);
        ConversationsManager& sidebar = account.conversations();
        sidebar.applyLocalTeamState(teamId, state);

        ChannelTree tree;
        QVERIFY(tree.setVisibleAccountRoots({account.id()}));
        QVERIFY(tree.registerAccount(account));
        tree.addTeam(backend, *team);
        tree.setConversationSearchTerm(QStringLiteral("searchable"));

        const auto findRow = [&tree](const QString& id) -> SidebarTreeNode* {
            for (int i = 0; i < tree.topLevelItemCount(); ++i) {
                SidebarTreeNode* teamRow = tree.topLevelItem(i);
                for (int j = 0; j < teamRow->childCount(); ++j) {
                    SidebarTreeNode* categoryRow = teamRow->childNode(j);
                    for (int k = 0; k < categoryRow->childCount(); ++k) {
                        SidebarTreeNode* row = categoryRow->childNode(k);
                        if (row->data(ChannelTree::ItemIdRole).toString() == id) {
                            return row;
                        }
                    }
                }
            }
            return nullptr;
        };
        SidebarTreeNode* dmRow = findRow(channelId);
        SidebarTreeNode* gmRow = findRow(groupId);
        QVERIFY(dmRow);
        QVERIFY(gmRow);
        const auto visibleSearchIds = [&tree] {
            QStringList ids;
            for (int i = 0; i < tree.topLevelItemCount(); ++i) {
                SidebarTreeNode* teamRow = tree.topLevelItem(i);
                for (int j = 0; j < teamRow->childCount(); ++j) {
                    SidebarTreeNode* categoryRow = teamRow->childNode(j);
                    for (int k = 0; k < categoryRow->childCount(); ++k) {
                        SidebarTreeNode* row = categoryRow->childNode(k);
                        if (row->data(ChannelTree::ItemKindRole).toInt()
                                == ChannelTree::ChannelItemKind && !tree.isNodeHidden(row)) {
                            ids.push_back(row->data(ChannelTree::ItemIdRole)
                                              .toString());
                        }
                    }
                }
            }
            return ids;
        };
        const QStringList initialRows = visibleSearchIds();
        QCOMPARE(initialRows.size(), 2);
        const SidebarCategory* category = sidebar.teamState(teamId)->category(dm.id);
        QVERIFY(!category->channelIds.contains(channelId));
        QVERIFY(!category->channelIds.contains(groupId));

        // Switching between results must not enqueue a category admission,
        // rebuild the tree, or move Qt's highlight to an unrelated row.
        // Use the view's real selection model, not just programmatic
        // navigation: the bug left the ChatArea correct but the highlight wrong.
        tree.setCurrentItem(dmRow, 0, QItemSelectionModel::ClearAndSelect);
        QCOMPARE(tree.currentItem(), dmRow);
        QTest::qWait(20);
        QCOMPARE(tree.currentItem(), dmRow);
        QCOMPARE(tree.selectedItems().size(), 1);
        QCOMPARE(tree.selectedItems().first(), dmRow);
        QVERIFY(!category->channelIds.contains(channelId));
        QVERIFY(dmRow->ownerModel() == tree.sidebarModel());
        QCOMPARE(visibleSearchIds(), initialRows);

        tree.setCurrentItem(gmRow, 0, QItemSelectionModel::ClearAndSelect);
        QCOMPARE(tree.currentItem(), gmRow);
        QTest::qWait(20);
        QCOMPARE(tree.currentItem(), gmRow);
        QCOMPARE(tree.selectedItems().size(), 1);
        QCOMPARE(tree.selectedItems().first(), gmRow);
        QCOMPARE(tree.currentItem()->data(ChannelTree::ItemIdRole).toString(),
                 groupId);
        QVERIFY(!category->channelIds.contains(groupId));
        QVERIFY(gmRow->ownerModel() == tree.sidebarModel());
        QCOMPARE(visibleSearchIds(), initialRows);

        // This test deliberately has no ChatArea stack: it checks the real
        // QTreeView selection model without initializing chat/network UI.
        // Clearing search does not admit an old conversation.
        tree.setConversationSearchTerm(QString());
        QVERIFY(!category->channelIds.contains(groupId));
    }

    void sendingOrReceivingInRecentCategoryCannotActivateAnotherRow()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        Storage& storage = backend.getStorage();
        QVERIFY(storage.addUser(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("self-user")},
            {QStringLiteral("username"), QStringLiteral("self")},
        }, true));
        BackendTeam* team = storage.addTeam(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("team-id")},
            {QStringLiteral("name"), QStringLiteral("test-team")},
            {QStringLiteral("display_name"), QStringLiteral("Test team")},
        });
        QVERIFY(team);

        const auto addGroup = [&](const QString& id, int timestamp) {
            return storage.addGroupChannel(QJsonObject {
                {QStringLiteral("id"), id},
                {QStringLiteral("type"), QStringLiteral("G")},
                {QStringLiteral("name"), id},
                {QStringLiteral("display_name"), id},
                {QStringLiteral("create_at"), 1},
                {QStringLiteral("last_post_at"), timestamp},
            });
        };
        BackendChannel* first = addGroup(QStringLiteral("gm-first"), 100);
        BackendChannel* second = addGroup(QStringLiteral("gm-second"), 200);
        BackendChannel* third = addGroup(QStringLiteral("gm-third"), 300);
        QVERIFY(first && second && third);

        SidebarCategory directs;
        directs.id = QStringLiteral("dm-category");
        directs.teamId = team->id;
        directs.type = QStringLiteral("direct_messages");
        directs.sorting = QStringLiteral("recent");
        directs.channelIds = QStringList {first->id, second->id, third->id};
        SidebarTeamState state;
        state.order = QStringList {directs.id};
        state.categories.insert(directs.id, directs);
        ConversationsManager& sidebar = account.conversations();
        sidebar.applyLocalTeamState(team->id, state);

        QStackedWidget stack;
        ChannelTree tree;
        tree.setChatAreaStackedWidget(&stack);
        QVERIFY(tree.setVisibleAccountRoots({account.id()}));
        QVERIFY(tree.registerAccount(account));
        tree.addTeam(backend, *team);
        // In the real window this is part of startup: it subscribes to
        // ConversationsManager::categoriesChanged. Without it the test's local
        // category updates never reach the tree.
        tree.populateSidebars(backend);
        sidebar.applyLocalTeamState(team->id, state);

        const auto rowFor = [&tree](const QString& id) -> SidebarTreeNode* {
            for (int i = 0; i < tree.topLevelItemCount(); ++i) {
                auto* teamRow = tree.topLevelItem(i);
                for (int j = 0; j < teamRow->childCount(); ++j) {
                    auto* category = teamRow->childNode(j);
                    for (int k = 0; k < category->childCount(); ++k) {
                        auto* item = category->childNode(k);
                        if (item->data(ChannelTree::ItemIdRole).toString() == id)
                            return item;
                    }
                }
            }
            return nullptr;
        };

        SidebarTreeNode* selected = rowFor(first->id);
        QVERIFY(selected);
        QVERIFY(rowFor(second->id));
        QVERIFY(rowFor(third->id));
        tree.setCurrentItem(selected, 0, QItemSelectionModel::ClearAndSelect);
        QPointer<ChatArea> activePage = tree.getCurrentPage();
        QVERIFY(activePage);
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), first);
        QCOMPARE(tree.currentItem(), selected);
        QVERIFY(tree.isNodeSelected(selected));

        QSignalSpy activations(&tree, &ChannelTree::channelActivated);
        int selectionNotifications = 0;
        connect(&tree, &ChannelTree::currentItemChanged, &tree,
                [&](SidebarTreeNode*, SidebarTreeNode*) { ++selectionNotifications; });

        // A locally acknowledged outgoing post promotes the selected conversation
        // from the bottom of Recent to the top. Intermediate Qt indices are
        // not a request to navigate to a neighbouring conversation.
        const BackendPost ownPost(QJsonObject{
            {"id", "sent"}, {"channel_id", first->id}, {"user_id", "self-user"},
            {"message", "sent"}, {"create_at", 500}}, storage);
        emit backend.localPostAccepted(*first, ownPost);
        QCOMPARE(selectionNotifications, 0);
        QCOMPARE(tree.currentItem(), selected);
        QCOMPARE(tree.selectedItems().size(), 1);
        QCOMPARE(tree.selectedItems().first(), selected);
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), first);
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        QCOMPARE(selected->parentNode()->indexOfChild(selected), 0);

        // Incoming activity promotes a different conversation above the
        // selected one. The active conversation and its selection stay put.
        const BackendPost incoming(QJsonObject{
            {"id", "incoming"}, {"channel_id", third->id}, {"user_id", "other"},
            {"message", "incoming"}, {"create_at", 600}}, storage);
        emit backend.onNewPost(*third, incoming);
        QCOMPARE(rowFor(third->id)->parentNode()->indexOfChild(rowFor(third->id)), 0);
        QCOMPARE(selectionNotifications, 0);
        QCOMPARE(tree.currentItem(), selected);
        QCOMPARE(tree.selectedItems().size(), 1);
        QCOMPARE(tree.selectedItems().first(), selected);
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), first);

        // Server-side category moves can reparent the selected item; they
        // are equally non-navigational and must retain its identity.
        SidebarCategory favorites;
        favorites.id = QStringLiteral("favorites");
        favorites.teamId = team->id;
        favorites.type = QStringLiteral("favorites");
        favorites.channelIds = QStringList {first->id};
        SidebarTeamState moved = state;
        moved.categories[directs.id].channelIds.removeAll(first->id);
        moved.categories.insert(favorites.id, favorites);
        moved.order.prepend(favorites.id);
        sidebar.applyLocalTeamState(team->id, moved);
        QCOMPARE(selectionNotifications, 0);
        QCOMPARE(tree.currentItem(), selected);
        QCOMPARE(tree.selectedItems().size(), 1);
        QCOMPARE(tree.selectedItems().first(), selected);
        QCOMPARE(selected->parentNode()->data(ChannelTree::ItemIdRole).toString(),
                 favorites.id);

        auto* header = selected->parentNode();
        tree.setNodeExpanded(header, false);
        QVERIFY(!tree.currentItem());
        QVERIFY(tree.selectedItems().isEmpty());
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        tree.setNodeExpanded(header, true);
        QCOMPARE(tree.currentItem(), selected);
        QVERIFY(tree.isNodeSelected(selected));
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        QCOMPARE(activations.count(), 0);
        selectionNotifications = 0;

        // Explicit user navigation must still work after all reconciliations.
        SidebarTreeNode* other = rowFor(second->id);
        QVERIFY(other);
        tree.setCurrentItem(other, 0, QItemSelectionModel::ClearAndSelect);
        QCOMPARE(selectionNotifications, 1);
        QCOMPARE(tree.currentItem(), other);
        // No queued selection rollback may override a subsequent user choice.
        QCoreApplication::processEvents();
        QCOMPARE(selectionNotifications, 1);
        QCOMPARE(tree.currentItem(), other);
        QCOMPARE(activations.count(), 1);
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), second);

        // A DM/GM row is a projection. Keep it across search when it belongs
        // to the ordinary sidebar, and keep the live chat even if the server
        // snapshot drops the row while the other page is already materialized.
        QVERIFY(tree.openChannelForAccount(first->id, account.id()));
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        state.categories[directs.id].sorting = QStringLiteral("manual");
        sidebar.applyLocalTeamState(team->id, state);
        QCOMPARE(selected->parentNode()->indexOfChild(selected), 0);

        activations.clear();
        tree.setConversationSearchTerm(QStringLiteral("gm-second"));
        QCOMPARE(rowFor(first->id), selected);
        QCOMPARE(rowFor(second->id), other);
        QVERIFY(tree.isNodeHidden(selected));
        QVERIFY(!tree.isNodeHidden(other));
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        tree.setConversationSearchTerm(QString());
        QCOMPARE(rowFor(first->id), selected);
        QCOMPARE(rowFor(second->id), other);
        QVERIFY(!tree.isNodeHidden(selected));

        SidebarTeamState withoutFirst = state;
        withoutFirst.categories[directs.id].channelIds.removeAll(first->id);
        sidebar.applyLocalTeamState(team->id, withoutFirst);
        QVERIFY(!rowFor(first->id));
        QVERIFY(!tree.currentItem());
        QVERIFY(activePage);
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), first);
        QCOMPARE(activePage->teamContextId(), team->id);
        QCOMPARE(activations.count(), 0);

        tree.openStoredChannelForAccount(second->id, account.id());
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), second);
        tree.openStoredChannelForAccount(first->id, account.id());
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        QVERIFY(tree.getCurrentPage());
        QCOMPARE(&tree.getCurrentPage()->getChannel(), first);
        QCOMPARE(activations.count(), 2);

        sidebar.applyLocalTeamState(team->id, state);
        QVERIFY(tree.currentItem());
        QCOMPARE(tree.currentItem(), rowFor(first->id));
        QCOMPARE(rowFor(second->id), other);
        QCOMPARE(tree.getCurrentPage(), activePage.data());
        QCOMPARE(activations.count(), 2);

        // A replacement sidebar is a projection over the same central
        // surface. It must reuse the page, not create a second timeline.
        {
            ChannelTree replacement;
            replacement.setChatAreaStackedWidget(&stack);
            QVERIFY(replacement.setVisibleAccountRoots({account.id()}));
            QVERIFY(replacement.registerAccount(account));
            replacement.addTeam(backend, *team);
            const int pagesBefore = stack.count();
            replacement.openStoredChannelForAccount(first->id, account.id());
            QCOMPARE(replacement.getCurrentPage(), activePage.data());
            QCOMPARE(stack.count(), pagesBefore);
        }
        QVERIFY(activePage);
        tree.setChatAreaStackedWidget(nullptr);

        // Losing channel membership still disposes of its page before the
        // backing BackendChannel can be deleted by Storage, even when no
        // sidebar is attached to the central host.
        emit first->onLeave();
        QVERIFY(activePage.isNull());
        QVERIFY(!rowFor(first->id));
    }
};

QTEST_MAIN(ChannelTreeSearchActivationTest)
#include "ChannelTreeSearchActivationTest.moc"
