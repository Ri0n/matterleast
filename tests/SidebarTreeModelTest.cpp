#include <QtTest>
#include <QAbstractItemModelTester>

#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarTreeModel.h"

using namespace Mattermost;

class SidebarTreeModelTest : public QObject
{
    Q_OBJECT
private slots:
    void incrementalMovesKeepIndexesAndRoles()
    {
        SidebarTreeModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        auto* teamA = new SidebarTreeNode;
        auto* teamB = new SidebarTreeNode;
        auto* channelA = new SidebarTreeNode;
        auto* channelB = new SidebarTreeNode;
        teamA->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        teamB->setData(SidebarItem::AccountIdRole, QStringLiteral("b"));
        channelA->setData(SidebarItem::IdRole, QStringLiteral("same"));
        channelB->setData(SidebarItem::IdRole, QStringLiteral("same"));
        channelA->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        channelB->setData(SidebarItem::AccountIdRole, QStringLiteral("b"));
        QVERIFY(teamA->insertChild(0, channelA));
        QVERIFY(teamB->insertChild(0, channelB));
        QVERIFY(model.rootNode()->insertChild(0, teamA));
        QVERIFY(model.rootNode()->insertChild(1, teamB));
        const QPersistentModelIndex a(model.indexForNode(channelA));
        const QPersistentModelIndex b(model.indexForNode(channelB));
        QVERIFY(a.isValid() && b.isValid());
        QVERIFY(model.rootNode()->insertChild(0, teamB));
        QCOMPARE(a.parent().row(), 1);
        QCOMPARE(b.parent().row(), 0);
        QCOMPARE(a.data(SidebarItem::AccountIdRole).toString(), QStringLiteral("a"));
        QCOMPARE(b.data(SidebarItem::AccountIdRole).toString(), QStringLiteral("b"));

        auto* category = new SidebarTreeNode;
        QVERIFY(teamA->insertChild(1, category));
        QVERIFY(category->insertChild(0, channelA));
        QCOMPARE(a.parent(), model.indexForNode(category));
        QCOMPARE(model.node(a), channelA);
        QVERIFY(teamA->insertChild(0, channelA));
        QCOMPARE(a.parent(), model.indexForNode(teamA));
        QCOMPARE(a.row(), 0);
        QVERIFY(teamA->insertChild(1, channelA));
        QCOMPARE(a.row(), 1);
        QVERIFY(!channelA->insertChild(0, teamA)); // cycle
        QCOMPARE(moves.count(), 4);

        QSignalSpy changes(&model, &QAbstractItemModel::dataChanged);
        channelA->setData(SidebarItem::UnreadRole, true);
        QCOMPARE(changes.count(), 1);
        QVERIFY(a.data(SidebarItem::UnreadRole).toBool());
        QVERIFY(!b.data(SidebarItem::UnreadRole).toBool());
        channelA->setData(SidebarItem::UnreadRole, true);
        QCOMPARE(changes.count(), 1);

        delete teamA->takeChild(1);
        QVERIFY(!a.isValid());
        QVERIFY(b.isValid());
        QCOMPARE(resets.count(), 0);
    }
};

QTEST_GUILESS_MAIN(SidebarTreeModelTest)
#include "SidebarTreeModelTest.moc"
