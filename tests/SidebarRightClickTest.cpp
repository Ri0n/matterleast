#include <QtTest>
#include <type_traits>

#include <QApplication>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTreeWidgetItem>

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
    void rightClickDoesNotSelectOrOpenAnotherConversation()
    {
        ChannelTree channels;
        ChannelQuickList unread;
        AttentionList attention;
        const auto check = [](auto* view) {
            using Row = std::remove_pointer_t<decltype(view->currentItem())>;
            // Exercise mouse routing without opening a modal context menu.
            view->setContextMenuPolicy(Qt::NoContextMenu);
            view->setHeaderHidden(true);
            view->setRootIsDecorated(false);
            view->resize(360, 180);

            const auto addConversation = [view](const QString& label, const QString& id) -> Row* {
                if constexpr (std::is_same_v<Row, SidebarTreeNode>) {
                    auto* row = new SidebarTreeNode;
                    row->setText(label);
                    row->setData(SidebarItem::KindRole, SidebarItem::Channel);
                    row->setData(SidebarItem::IdRole, id);
                    view->addTopLevelItem(row);
                    return row;
                } else {
                    auto* row = new Row(view);
                    row->setText(0, label);
                    row->setData(0, SidebarItem::KindRole, SidebarItem::Channel);
                    row->setData(0, SidebarItem::IdRole, id);
                    return row;
                }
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
        QCOMPARE(view.topLevelItemCount(), 2);
        auto* active = view.topLevelItem(0);
        auto* target = view.topLevelItem(1);
        QVERIFY(active->data(0, SidebarItem::AccountIdRole)
                != target->data(0, SidebarItem::AccountIdRole));
        Backend* expected = target->data(0, SidebarItem::AccountIdRole).toString() == "a"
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
