#include <QtTest>

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QList>
#include <QSignalSpy>
#include <QScrollBar>
#include <QScopeGuard>

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/FollowingModel.h"
#include "channel-tree/AttentionList.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/SidebarItem.h"
#include "Settings.h"
#include "options/MLOptions.h"

using namespace Mattermost;

class SidebarRightClickTest : public QObject
{
    Q_OBJECT

private slots:
    void flatSearchRemainsAppliedDuringIncrementalChanges()
    {
        SidebarTreeView view;
        auto* alpha = view.appendNode();
        alpha->setText(QStringLiteral("Alpha"));
        view.setFlatTextFilter(QStringLiteral("alp"));
        QVERIFY(!view.isNodeHidden(alpha));
        auto* beta = view.appendNode();
        beta->setText(QStringLiteral("Beta"));
        QVERIFY(view.isNodeHidden(beta));
        const QPersistentModelIndex retained(view.indexFromItem(alpha));
        QVERIFY(view.sidebarModel()->rootNode()->insertChild(0, beta));
        QVERIFY(view.isNodeHidden(beta));
        QVERIFY(!view.isNodeHidden(alpha));
        QCOMPARE(view.itemFromIndex(retained), alpha);
        beta->setText(QStringLiteral("Alpine"));
        QVERIFY(!view.isNodeHidden(beta));
        alpha->setText(QStringLiteral("Other"));
        QVERIFY(view.isNodeHidden(alpha));
        view.setFlatTextFilter({});
        QVERIFY(!view.isNodeHidden(alpha));
        QVERIFY(!view.isNodeHidden(beta));
    }

    void unreadCategoryToggleKeepsThePhysicalBranchExpanded_data()
    {
        QTest::addColumn<bool>("rtl");
        QTest::newRow("left-to-right") << false;
        QTest::newRow("right-to-left") << true;
    }

    void unreadCategoryToggleKeepsThePhysicalBranchExpanded()
    {
        QFETCH(bool, rtl);
        auto* option = MLOptions::instance()->optionObject<bool>(SHOW_UNREAD_IN_COLLAPSED, false);
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(true);

        ChannelTree tree;
        tree.setHeaderHidden(true);
        tree.setRootIsDecorated(true);
        tree.setIndentation(16);
        tree.setLayoutDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
        tree.resize(360, 220);
        // Enough content above and below the category that no end-of-list
        // scrollbar clamp is needed during a visibility-only update.
        for (int i = 0; i < 12; ++i)
            tree.appendNode()->setText(QStringLiteral("Above %1").arg(i));
        auto* category = tree.appendNode();
        category->setText(QStringLiteral("Category A"));
        category->setData(SidebarItem::KindRole, SidebarItem::Category);
        category->setData(SidebarItem::IdRole, QStringLiteral("category-a"));
        const auto child = [&](const QString& name, bool unread) {
            auto* row = category->appendChild();
            row->setText(name);
            row->setData(SidebarItem::KindRole, SidebarItem::Channel);
            row->setData(SidebarItem::UnreadRole, unread);
            return row;
        };
        auto* unreadA = child(QStringLiteral("Unread A"), true);
        auto* read = child(QStringLiteral("Read"), false);
        auto* unreadB = child(QStringLiteral("Unread B"), true);
        for (int i = 0; i < 20; ++i)
            tree.appendNode()->setText(QStringLiteral("Below %1").arg(i));

        // Exercise the native expander/keyboard path with the same
        // visibility-only projection that the window applies to children.
        connect(&tree, &ChannelTree::categoryPresentationChanged, &tree, [&] {
            if (!tree.categoryShowsUnread(category))
                return;
            QVERIFY(tree.isNodeExpanded(category));
            for (int i = 0; i < category->childCount(); ++i) {
                auto* row = category->childNode(i);
                tree.setNodeHidden(row, tree.categoryIsCollapsed(category)
                    && !row->data(SidebarItem::UnreadRole).toBool());
            }
        });
        tree.show();
        tree.setNodeExpanded(category, true);
        tree.scrollToItem(category, QAbstractItemView::PositionAtTop);
        QTRY_VERIFY(tree.verticalScrollBar()->value() > 0);
        QTRY_VERIFY(tree.visualItemRect(unreadA).isValid());
        tree.setAnimated(true);

        const QPersistentModelIndex retained(tree.indexFromItem(unreadA));
        const auto top = tree.visualItemRect(category).top();
        const auto scroll = tree.verticalScrollBar()->value();
        QSignalSpy nativeCollapsed(&tree, &QTreeView::collapsed);
        QSignalSpy nativeExpanded(&tree, &QTreeView::expanded);
        QSignalSpy projected(&tree, &ChannelTree::categoryPresentationChanged);
        const auto branchPosition = [&] {
            const QRect rect = tree.visualItemRect(category);
            return QPoint(rtl ? rect.right() + tree.indentation() / 2
                              : rect.left() - tree.indentation() / 2, rect.center().y());
        };
        QVERIFY(tree.viewport()->rect().contains(branchPosition()));
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, branchPosition());
        QVERIFY(tree.categoryIsCollapsed(category));
        QVERIFY(tree.isNodeExpanded(category));
        QVERIFY(tree.isNodeHidden(read));
        QVERIFY(!tree.isNodeHidden(unreadA));
        QVERIFY(!tree.isNodeHidden(unreadB));
        QCOMPARE(tree.itemFromIndex(retained), unreadA);
        QCOMPARE(tree.visualItemRect(category).top(), top);
        QCOMPARE(tree.verticalScrollBar()->value(), scroll);
        QCOMPARE(projected.size(), 1);

        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, branchPosition());
        QVERIFY(!tree.categoryIsCollapsed(category));
        QVERIFY(!tree.isNodeHidden(read));
        QCOMPARE(tree.verticalScrollBar()->value(), scroll);
        QCOMPARE(projected.size(), 2);

        // Clicking the category title uses the same logical transition.
        for (bool expected : {true, false}) {
            QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree.visualItemRect(category).center());
            QCOMPARE(tree.categoryIsCollapsed(category), expected);
            QCOMPARE(tree.isNodeHidden(read), expected);
            QVERIFY(tree.isNodeExpanded(category));
            QCOMPARE(tree.verticalScrollBar()->value(), scroll);
        }
        QCOMPARE(projected.size(), 4);

        tree.setCurrentItem(unreadA);
        tree.setCurrentItem(category);
        QCOMPARE(tree.currentItem(), unreadA);
        QTest::keyClick(&tree, rtl ? Qt::Key_Right : Qt::Key_Left);
        QCOMPARE(tree.currentItem(), unreadA);
        QTest::keyClick(&tree, Qt::Key_Up);
        QCOMPARE(tree.itemFromIndex(tree.highlightedIndex()), category);
        QCOMPARE(tree.currentItem(), unreadA);
        QTest::keyClick(&tree, Qt::Key_Return);
        QVERIFY(tree.isNodeHidden(read));
        QTest::keyClick(&tree, Qt::Key_Return);
        QVERIFY(!tree.isNodeHidden(read));
        QTest::keyClick(&tree, Qt::Key_Up);
        QCOMPARE(tree.currentItem(), tree.topLevelItem(11));
        QTest::keyClick(&tree, Qt::Key_Down);
        QCOMPARE(tree.itemFromIndex(tree.highlightedIndex()), category);
        QTest::keyClick(&tree, Qt::Key_Down);
        QVERIFY(!tree.highlightedIndex().isValid());
        QCOMPARE(tree.currentItem(), unreadA);
        QCOMPARE(nativeCollapsed.size(), 0);
        QCOMPARE(nativeExpanded.size(), 0);
        QCOMPARE(projected.size(), 6);
        QVERIFY(tree.isNodeExpanded(category));

        // With the option off, the regular Qt tree expander still works.
        option->setValue(false);
        tree.setAnimated(false);
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, branchPosition());
        QTRY_VERIFY(!tree.isNodeExpanded(category));
        QCOMPARE(nativeCollapsed.size(), 1);
    }

    void rightClickDoesNotSelectOrOpenAnotherConversation()
    {
        ChannelTree channels;
        ChannelQuickList unread;
        AttentionList attention;
        const auto check = [](SidebarTreeView* view) {
            // Exercise mouse routing without opening a modal context menu.
            view->setContextMenuPolicy(Qt::NoContextMenu);
            view->setHeaderHidden(true);
            view->setRootIsDecorated(false);
            view->resize(360, 180);

            const auto addConversation = [view](const QString& label, const QString& id) {
                auto* row = view->appendNode();
                row->setText(label);
                row->setData(SidebarItem::KindRole, SidebarItem::Channel);
                row->setData(SidebarItem::IdRole, id);
                return row;
            };
            auto* active = addConversation(QStringLiteral("Current conversation"),
                                           QStringLiteral("current"));
            auto* other = addConversation(QStringLiteral("Other conversation"),
                                          QStringLiteral("other"));

            view->show();
            view->setCurrentItem(nullptr);
            QSignalSpy selectionChanges(view->selectionModel(), &QItemSelectionModel::currentChanged);
            QFocusEvent focus(QEvent::FocusIn, Qt::TabFocusReason);
            QApplication::sendEvent(view, &focus);
            QVERIFY(!view->currentItem());
            QCOMPARE(selectionChanges.size(), 0);

            QTest::keyClick(view, Qt::Key_Down);
            QCOMPARE(view->currentItem(), active);
            QCOMPARE(selectionChanges.size(), 1);
            selectionChanges.clear();
            const QRect otherRect = view->visualItemRect(other);
            QVERIFY(otherRect.isValid());
            QVERIFY(view->viewport()->rect().contains(otherRect.center()));

            QTest::mouseClick(view->viewport(), Qt::RightButton, Qt::NoModifier,
                              otherRect.center());
            QCOMPARE(view->currentItem(), active);
            QCOMPARE(selectionChanges.size(), 0);

            QTest::mouseClick(view->viewport(), Qt::RightButton, Qt::NoModifier,
                              view->visualItemRect(active).center());
            QCOMPARE(view->currentItem(), active);
            QCOMPARE(selectionChanges.size(), 0);

            // Ordinary left-click navigation is unaffected.
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                              otherRect.center());
            QCOMPARE(view->currentItem(), other);
            QCOMPARE(selectionChanges.size(), 1);
            view->hide();
        };
        check(&channels);
        check(&unread);
        check(&attention);
    }

    void mergedActivityReplaysRefreshDuringCountNotification()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(first);
        auto secondSession = AccountTestSession::create(second);
        for (auto* account : {&first, &second}) {
            account->storage()->addUser(QJsonObject {{"id", "user"}, {"username", "tester"}}, true);
            QVERIFY(account->storage()->addGroupChannel(QJsonObject {
                {"id", "channel"}, {"type", "G"}, {"display_name", "Channel A"}}));
        }
        ChannelQuickList view;
        view.setUnreadFilters({false, false, false});
        view.setAccounts({{"a", &first}, {"b", &second}});
        QList<uint32_t> counts;
        connect(&view, &ChannelQuickList::attentionCountChanged, &view, [&](uint32_t count) {
            counts.append(count);
            if (count == 1)
                second.following().markPostUnread("channel", "thread-b", "post-b", 2000);
        });
        first.following().markPostUnread("channel", "thread-a", "post-a", 1000);
        QTRY_COMPARE(view.topLevelItemCount(), 2);
        QVERIFY(!counts.isEmpty());
        QCOMPARE(counts.last(), uint32_t(2));
    }

    void contextMenuStillTargetsPointedFollowingRow()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("a"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("b"));
        auto firstSession = AccountTestSession::create(first);
        auto secondSession = AccountTestSession::create(second);
        for (auto* owner : {&first, &second}) {
            owner->storage()->addUser(
                QJsonObject {{"id", "user"}, {"username", "tester"}}, true);
            QVERIFY(owner->storage()->addGroupChannel(
                QJsonObject {{"id", "target-id"}, {"type", "G"},
                             {"display_name", "Target conversation"}}));
            owner->following().markPostUnread(
                "target-id", "same-thread", "unread-post", 1000);
        }

        ChannelQuickList view;
        view.setUnreadFilters({true, false, false});
        view.setAccounts({{"a", &first}, {"b", &second}});
        view.resize(360, 160);
        view.show();
        QCOMPARE(view.topLevelItemCount(), 5);
        QVERIFY(view.topLevelItem(2)->data(SidebarItem::QueueDividerRole).toBool());
        auto* active = view.topLevelItem(0);
        auto* target = view.topLevelItem(1);
        QCOMPARE(active->data(SidebarItem::ThreadIdRole).toString(), QStringLiteral("same-thread"));
        QCOMPARE(target->data(SidebarItem::ThreadIdRole).toString(), QStringLiteral("same-thread"));
        QVERIFY(active->data(SidebarItem::AccountIdRole)
                != target->data(SidebarItem::AccountIdRole));
        Backend* expected = target->data(SidebarItem::AccountIdRole).toString() == "a"
            ? firstSession.get() : secondSession.get();
        view.setCurrentItem(active);

        int requests = 0;
        QString requestedChannel;
        Backend* requestedOwner = nullptr;
        QPoint requestedPosition;
        connect(&view, &ChannelQuickList::channelContextMenuRequested, &view,
                [&](const QString& channelId, const QPoint& globalPos, Backend* owner) {
            ++requests;
            requestedChannel = channelId;
            requestedOwner = owner;
            requestedPosition = globalPos;
        });
        const QPoint pos = view.visualItemRect(target).center();
        QVERIFY(view.viewport()->rect().contains(pos));
        const QPoint global = view.viewport()->mapToGlobal(pos);
        QContextMenuEvent context(QContextMenuEvent::Mouse, pos, global);
        QApplication::sendEvent(view.viewport(), &context);
        QCOMPARE(requests, 1);
        QCOMPARE(requestedChannel, QStringLiteral("target-id"));
        QCOMPARE(requestedOwner, expected);
        QCOMPARE(requestedPosition, global);
        QCOMPARE(view.currentItem(), active);
    }
};

QTEST_MAIN(SidebarRightClickTest)
#include "SidebarRightClickTest.moc"
