#include <QtTest>
#include <QMenu>
#include <QInputDialog>
#include "backend/ConversationAliasService.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QList>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QScrollBar>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QPainter>
#include "ui/FocusColor.h"

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "SidebarThreadFixture.h"
#include "backend/FollowingModel.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/SidebarItem.h"
#include "Settings.h"
#include "options/MLOptions.h"

using namespace Mattermost;

class SidebarRightClickTest : public QObject
{
    Q_OBJECT


private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("MatterLeastTest"));
        QCoreApplication::setApplicationName(QStringLiteral("sidebar-right-click-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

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

    void categoryHoverUsesActiveSidebarButtonInk()
    {
        ChannelTree tree;
        auto* category = tree.appendNode();
        category->setText(QStringLiteral("Category A"));
        category->setData(SidebarItem::KindRole, int(SidebarItem::Category));
        category->setData(SidebarItem::CategoryActionRole, true);
        auto* delegate = tree.itemDelegate();
        const QScopedValueRollback<SelectionColors> restore(selectionColors(), SelectionColors{});
        const auto render = [&](bool hover) {
            QStyleOptionViewItem option;
            option.initFrom(&tree);
            option.rect = QRect(0, 0, 400, 40);
            option.state.setFlag(QStyle::State_MouseOver, hover);
            option.palette.setColor(QPalette::Highlight, QColor("#145ecc"));
            QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            delegate->paint(&painter, option, tree.indexFromItem(category));
            painter.end();
            return image;
        };
        const auto normal = render(false);
        const auto nativeHover = render(true);
        selectionColors().sidebarButtons.activeText = QColor("#ca1242");
        QCOMPARE(render(false), normal);
        const auto hovered = render(true);
        QVERIFY(hovered != nativeHover);
        const auto hasActiveInk = [&](int left, int right) {
            for (int y = 0; y < hovered.height(); ++y) {
                for (int x = left; x < right; ++x) {
                    const auto pixel = hovered.pixelColor(x, y);
                    if (pixel.alpha() > 50 && pixel.red() > 190 && pixel.green() < 30) return true;
                }
            }
            return false;
        };
        QVERIFY(hasActiveInk(30, 300));
        QVERIFY(hasActiveInk(370, 400));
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
    }

    void threadTitleTracksLateProfile()
    {
        SingleAccountTestSession fixture(QStringLiteral("author-test"));
        ChannelTree tree;
        QVERIFY(tree.registerAccount(fixture.account));
        auto* delegate = tree.findChild<ChannelItemDelegate*>();
        QVERIFY(delegate && delegate->threadTitle);
        auto* row = tree.appendNode();
        row->setData(SidebarItem::KindRole, SidebarItem::Thread);
        row->setData(SidebarItem::AccountIdRole, fixture.account.id());
        row->setData(SidebarItem::UserIdRole, "author-a");
        row->setData(SidebarItem::ThreadTitleRole, "12:34");
        const auto index = tree.indexFromItem(row);
        const auto initial = delegate->threadTitle(index);
        QVERIFY(fixture.account.storage()->addUser(
            {{"id", "author-a"}, {"username", "author-a"}, {"first_name", "Author"}}, false));
        const auto resolved = delegate->threadTitle(index);
        QVERIFY(resolved != initial);
        QVERIFY(resolved.contains("Author"));
        QVERIFY(resolved.endsWith("12:34"));
    }

    void explicitlyUnreadThreadTrees()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("account-a"));
        auto session = AccountTestSession::create(account);
        account.storage()->addUser(QJsonObject{{"id", "user-a"}, {"username", "user-a"}}, true);
        QVERIFY(account.storage()->addGroupChannel(QJsonObject{
            {"id", "group-a"}, {"type", "G"}, {"display_name", "Group A"}}));
        ChannelTree tree;
        QVERIFY(tree.registerAccount(account));
        auto* category = tree.appendNode();
        category->setData(SidebarItem::KindRole, SidebarItem::Category);
        auto* parent = category->appendChild();
        parent->setData(SidebarItem::KindRole, SidebarItem::Channel);
        parent->setData(SidebarItem::AccountIdRole, account.id());
        parent->setData(SidebarItem::IdRole, "group-a");
        tree.setNodeExpanded(category, true);
        tree.show();
        const quint64 now = QDateTime::currentMSecsSinceEpoch();
        account.following().markPostUnread("group-a", "root-a", "reply-a", now);
        account.following().markPostUnread("group-a", "old", "reply-b", now - 61ULL * 86400000);
        QCOMPARE(parent->childCount(), 0);
        tree.setThreadFilter(2, true);
        QTRY_COMPARE(parent->childCount(), 1);
        QVERIFY(tree.hasUnreadThread(account.id(), "group-a"));
        QVERIFY(!parent->data(SidebarItem::UnreadRole).toBool());
        QCOMPARE(parent->childNode(0)->data(SidebarItem::ThreadIdRole).toString(), QString("root-a"));
        QVERIFY(tree.isNodeExpanded(parent));
        QVERIFY(!parent->childNode(0)->flags().testFlag(Qt::ItemIsDragEnabled));
        tree.setNodeExpanded(parent, false);
        QVERIFY(tree.isNodeExpanded(parent));
        const auto rect = tree.visualItemRect(parent->childNode(0));
        const auto gutter = QPoint(rect.left() + 12, rect.center().y());
        QSignalSpy navigation(&tree, &SidebarTreeView::currentItemChanged);
        QTest::mousePress(tree.viewport(), Qt::LeftButton, {}, gutter);
        QTest::mouseRelease(tree.viewport(), Qt::LeftButton, {}, rect.center());
        QCOMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::Thread));
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, {}, gutter);
        QTRY_COMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::ThreadBranch));
        QVERIFY(MLOptions::instance()->persistenceHealthy());
        const auto folded = tree.visualItemRect(parent->childNode(0));
        QVERIFY(folded.height() >= 12 && folded.height() < rect.height());
        QVERIFY(parent->childNode(0)->data(SidebarItem::UnreadRole).toBool());
        QVERIFY(tree.hasUnreadThread(account.id(), "group-a"));
        account.setThreadMode("group-a", ThreadDisplayMode::Inline);
        QTRY_COMPARE(parent->childCount(), 0);
        QVERIFY(!tree.hasUnreadThread(account.id(), "group-a"));
        account.setThreadMode("group-a", ThreadDisplayMode::Default);
        QTRY_COMPARE(parent->childCount(), 1);
        QCOMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::ThreadBranch));
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, {}, folded.center());
        QTRY_COMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::Thread));
        QCOMPARE(navigation.size(), 0);
        const auto render = [&] { return tree.viewport()->grab(rect).toImage(); };
        const auto original = render();
        account.aliases().save("group-a", {}, "Channel alias");
        QCOMPARE(render(), original);
        account.aliases().save("group-a", "root-a", "Thread alias");
        QVERIFY(render() != original);
        account.aliases().save("group-a", "root-a", {});
        account.aliases().save("group-a", {}, {});
        account.backend()->serverPostEdited("group-a", QJsonObject{
            {"id", "root-a"}, {"message", " "}, {"file_ids", QJsonArray{"file-a"}}});
        QTRY_COMPARE(parent->childNode(0)->text(), ChannelTree::tr("Attachment"));
        tree.setCurrentItem(parent);
        QTest::keyClick(&tree, Qt::Key_Left);
        QTRY_COMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::ThreadBranch));
        tree.setContextMenuPolicy(Qt::CustomContextMenu);
        const auto toggleTree = [&tree, parent] {
            QString label;
            QObject timerContext;
            QTimer::singleShot(0, &timerContext, [&tree, &label] {
                auto* menu = tree.findChild<QMenu*>("conversationActionsMenu");
                if (!menu) return;
                menu->close();
                if (auto* action = menu->findChild<QAction*>("toggleThreadTree")) {
                    label = action->text();
                    action->trigger();
                }
            });
            const QPoint pos = tree.visualItemRect(parent).center();
            QContextMenuEvent context(QContextMenuEvent::Mouse, pos, tree.viewport()->mapToGlobal(pos));
            QApplication::sendEvent(tree.viewport(), &context);
            return label;
        };
        QCOMPARE(toggleTree(), ChannelTree::tr("Disable thread tree"));
        QTRY_COMPARE(parent->childCount(), 0);
        QVERIFY(!tree.hasUnreadThread(account.id(), "group-a"));
        QVERIFY(account.following().manuallyUnread("group-a", "root-a"));
        QCOMPARE(toggleTree(), ChannelTree::tr("Enable thread tree"));
        QTRY_COMPARE(parent->childCount(), 1);
        QVERIFY(tree.hasUnreadThread(account.id(), "group-a"));
        QCOMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::ThreadBranch));
        QTest::keyClick(&tree, Qt::Key_Right);
        QTRY_COMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::Thread));
        QCOMPARE(tree.currentItem(), parent);
        QVERIFY(ThreadFollowService::hasAttachment({{"props", QJsonObject{{"attachments", QJsonArray{QJsonObject{}}}}}}));
        QVERIFY(!ThreadFollowService::hasAttachment({}));
        tree.setThreadFilter(0, false);
        QTRY_COMPARE(parent->childCount(), 0);
        QVERIFY(account.following().manuallyUnread("group-a", "root-a"));
    }

    void hiddenThreads()
    {
        SidebarThreadFixture fixture;
        fixture.seed(1000);
        if (QTest::currentTestFailed()) return;
        fixture.checkHidden("startup");
        if (QTest::currentTestFailed()) return;
        fixture.tree.setThreadFilter(2, false);
        QTRY_COMPARE(fixture.category->childNode(999)->childCount(), 5);
        fixture.tree.setThreadFilter(0, false);
        QTRY_COMPARE(fixture.category->childNode(999)->childCount(), 0);
        fixture.checkHidden("disabled");
    }

    void largeThreadTrees_data()
    {
        QTest::addColumn<int>("channels");
        QTest::newRow("many-channels") << 1000;
        QTest::newRow("one-channel") << 1;
    }

    void largeThreadTrees()
    {
        QFETCH(int, channels);
        SidebarThreadFixture fixture;
        fixture.seed(channels);
        if (QTest::currentTestFailed()) return;
        auto& tree = fixture.tree;
        auto& account = fixture.session.account;
        auto* category = fixture.category;
        const auto now = fixture.now;
        QElapsedTimer timer;
        timer.start();
        tree.setThreadFilter(2, false);
        auto* parent = category->childNode(0);
        QTRY_COMPARE(parent->childCount(), 5000 / channels);
        const auto initial = timer.restart();
        QCOMPARE(int(account.following().threadIndexes("group-0").size()), 5000 / channels);
        const auto branch = SidebarChannelSources::threadBranch(account, "group-0", now - 5001, false, {}, false);
        QCOMPARE(int(branch.rows.size()), 5000 / channels);
        QVERIFY(branch.unread);
        const QPersistentModelIndex original(tree.indexFromItem(parent->childNode(0)));
        QSignalSpy inserted(tree.model(), &QAbstractItemModel::rowsInserted);
        account.following().markPostUnread("group-0", "root-new", "reply-new", now + 1);
        QTRY_COMPARE(parent->childCount(), 5000 / channels + 1);
        qInfo() << "Thread tree initial and single insert (ms)" << initial << timer.elapsed();
        QCOMPARE(inserted.size(), 1);
        QVERIFY(original.isValid());
        QCOMPARE(original.row(), 1);
        const auto first = tree.visualItemRect(parent->childNode(0));
        const auto second = tree.visualItemRect(parent->childNode(1));
        const auto connector = [&] { return tree.viewport()->grab(
            QRect(second.left(), second.top(), 22, second.height())).toImage(); };
        const auto movePointer = [&](const QPoint& pos) {
            QMouseEvent event(QEvent::MouseMove, QPointF(pos), QPointF(tree.viewport()->mapToGlobal(pos)),
                              Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(tree.viewport(), &event);
        };
        movePointer(first.center());
        const auto idle = connector();
        const QPoint gutter(first.left() + 12, first.center().y());
        movePointer(gutter);
        QVERIFY(connector() != idle);
        movePointer(first.center());
        QCOMPARE(connector(), idle);
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, {}, gutter);
        QTRY_COMPARE(parent->childCount(), 1);
        QCOMPARE(parent->childNode(0)->data(SidebarItem::KindRole).toInt(), int(SidebarItem::ThreadBranch));
        QTest::mouseClick(tree.viewport(), Qt::LeftButton, {}, tree.visualItemRect(parent->childNode(0)).center());
        QTRY_COMPARE(parent->childCount(), 5000 / channels + 1);
        tree.setThreadFilter(0, false);
        QTRY_COMPARE(parent->childCount(), 0);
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
        auto* expected = target->data(SidebarItem::AccountIdRole).toString() == "a" ? &first : &second;
        auto* other = expected == &first ? &second : &first;
        view.setCurrentItem(active);
        const auto saved = Aliases::Store::instance().snapshot();
        const auto restore = qScopeGuard([&] { Aliases::Store::instance().replace(saved); });
        QSignalSpy changed(&expected->aliases(), &ConversationAliasService::changed);
        QSignalSpy unrelated(&other->aliases(), &ConversationAliasService::changed);
        // There is no ChannelTree in this fixture.
        QTimer::singleShot(0, &view, [&view] {
            auto* menu = view.findChild<QMenu*>("conversationActionsMenu");
            if (!menu) return;
            menu->close();
            if (auto* alias = menu->findChild<QAction*>("conversationAlias")) alias->trigger();
        });
        const QPoint pos = view.visualItemRect(target).center();
        QVERIFY(view.viewport()->rect().contains(pos));
        const QPoint global = view.viewport()->mapToGlobal(pos);
        QContextMenuEvent context(QContextMenuEvent::Mouse, pos, global);
        QApplication::sendEvent(view.viewport(), &context);
        auto* editor = view.findChild<QInputDialog*>();
        QVERIFY(editor);
        editor->setTextValue(QStringLiteral("Alias A"));
        editor->accept();
        QCOMPARE(changed.size(), 1);
        QCOMPARE(unrelated.size(), 0);
        QCOMPARE(expected->aliases().exact("target-id", "same-thread"), QStringLiteral("Alias A"));
        QCOMPARE(view.currentItem(), active);
    }
};

QTEST_MAIN(SidebarRightClickTest)
#include "SidebarRightClickTest.moc"
