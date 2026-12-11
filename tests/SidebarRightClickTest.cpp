#include <QtTest>

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QSignalSpy>

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/FollowingModel.h"
#include "channel-tree/AttentionList.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/SidebarItem.h"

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
            view->setCurrentItem(active);
            QSignalSpy selectionChanges(view->selectionModel(), &QItemSelectionModel::currentChanged);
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
        QSignalSpy counts(&view, &ChannelQuickList::attentionCountChanged);
        connect(&view, &ChannelQuickList::attentionCountChanged, &view, [&](uint32_t count) {
            if (count == 1)
                second.following().markPostUnread("channel", "thread-b", "post-b", 2000);
        });
        first.following().markPostUnread("channel", "thread-a", "post-a", 1000);
        QTRY_COMPARE(view.topLevelItemCount(), 2);
        QVERIFY(!counts.isEmpty());
        QCOMPARE(counts.last().first().toUInt(), uint(2));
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
