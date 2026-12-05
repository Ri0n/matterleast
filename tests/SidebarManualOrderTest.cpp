#include <QtTest>

#include "channel-tree/SidebarManualOrder.h"
#include "backend/SidebarCategoryOrderPolicy.h"
#include "channel-tree/SidebarChannelMovePolicy.h"

using namespace Mattermost;

class SidebarManualOrderTest : public QObject
{
    Q_OBJECT

private slots:
    void sharedCategoryDefaultsAndRestrictions()
    {
        SidebarCategory direct;
        direct.type = QStringLiteral("direct_messages");
        QCOMPARE(direct.effectiveSorting(), QStringLiteral("recent"));
        QVERIFY(!direct.supportsMute());
        QVERIFY(!direct.supportsManualSort());
        SidebarCategory custom;
        custom.type = QStringLiteral("custom");
        QCOMPARE(custom.effectiveSorting(), QStringLiteral("alpha"));
        QVERIFY(custom.supportsMute());
        QVERIFY(custom.supportsManualSort());
        custom.sorting = QStringLiteral("manual");
        QCOMPARE(custom.effectiveSorting(), QStringLiteral("manual"));
    }

    void alphaToManualPreservesDisplayedOrder()
    {
        const QStringList stored {QStringLiteral("z"), QStringLiteral("a"),
                                  QStringLiteral("c"), QStringLiteral("b")};
        const QStringList displayed {QStringLiteral("a"), QStringLiteral("b"),
                                     QStringLiteral("c"), QStringLiteral("z")};
        QCOMPARE(sidebarManualOrder(stored, displayed), displayed);
    }

    void semanticMovePreservesHiddenMembershipAndSorting()
    {
        SidebarTeamState state;
        SidebarCategory source;
        source.id = QStringLiteral("source");
        source.teamId = QStringLiteral("team");
        source.sorting = QStringLiteral("alpha");
        source.channelIds = QStringList{"hidden", "d", "b", "a"};
        SidebarCategory target = source;
        target.id = QStringLiteral("target");
        target.sorting = QStringLiteral("recent");
        target.channelIds = QStringList{"hidden2", "z", "c"};
        state.categories.insert(source.id, source);
        state.categories.insert(target.id, target);
        const auto visible = [](const SidebarCategory& category, bool) {
            return category.id == QLatin1String("source")
                ? QStringList{"a", "b", "d"} : QStringList{"c", "z"};
        };

        const auto reordered = prepareSidebarChannelMove(
            state, "team", "source", "source", "d", "a", false, true, visible);
        QVERIFY(reordered.has_value());
        QCOMPARE(reordered->category("source")->channelIds,
                 (QStringList{"d", "a", "b", "hidden"}));
        QCOMPARE(reordered->category("source")->sorting, QStringLiteral("manual"));

        const auto moved = prepareSidebarChannelMove(
            state, "team", "source", "target", "d", "z", false, true, visible);
        QVERIFY(moved.has_value());
        QCOMPARE(moved->category("source")->channelIds, (QStringList{"hidden", "b", "a"}));
        QCOMPARE(moved->category("source")->sorting, QStringLiteral("alpha"));
        QCOMPARE(moved->category("target")->channelIds, (QStringList{"c", "d", "z", "hidden2"}));
        QCOMPARE(moved->category("target")->sorting, QStringLiteral("manual"));

        const auto appended = prepareSidebarChannelMove(
            state, "team", "source", "target", "d", {}, false, false, visible);
        QVERIFY(appended.has_value());
        QCOMPARE(appended->category("target")->channelIds, (QStringList{"hidden2", "z", "c", "d"}));
        QCOMPARE(appended->category("target")->sorting, QStringLiteral("recent"));
        QCOMPARE(state.category("source")->channelIds, source.channelIds);
        QCOMPARE(state.category("target")->channelIds, target.channelIds);

        QVERIFY(!prepareSidebarChannelMove(state, "team", "source", "target",
                                           "missing", "c", false, true, visible));
        QVERIFY(!prepareSidebarChannelMove(state, "team", "source", "target",
                                           "d", "missing", false, true, visible));
        QVERIFY(!prepareSidebarChannelMove(state, "other-team", "source", "target",
                                           "d", "c", false, true, visible));
        auto foreignSource = state;
        foreignSource.categories[QStringLiteral("source")].teamId = QStringLiteral("other-team");
        QVERIFY(!prepareSidebarChannelMove(foreignSource, "team", "source", "target",
            source.channelIds.first(), QString(), false, false,
            [](const SidebarCategory& category, bool) { return category.channelIds; }));
        QVERIFY(!prepareSidebarChannelMove(state, "team", "source", "source",
                                           "b", "d", false, true, visible));
    }

    void dragInSortedCategoryUsesVisualAnchor()
    {
        QStringList order = sidebarManualOrder(
            {QStringLiteral("d"), QStringLiteral("c"),
             QStringLiteral("a"), QStringLiteral("b")},
            {QStringLiteral("a"), QStringLiteral("b"),
             QStringLiteral("c"), QStringLiteral("d")});
        QVERIFY(reorderSidebarChannel(order, QStringLiteral("d"),
                                      QStringLiteral("b"), true));
        QCOMPARE(order, (QStringList {QStringLiteral("a"), QStringLiteral("b"),
                                       QStringLiteral("d"), QStringLiteral("c")}));
    }

    void invisibleMembersArePreserved()
    {
        const QStringList order = sidebarManualOrder(
            {QStringLiteral("hidden1"), QStringLiteral("c"),
             QStringLiteral("a"), QStringLiteral("hidden2"),
             QStringLiteral("b")},
            {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")});
        QCOMPARE(order, (QStringList {QStringLiteral("a"), QStringLiteral("b"),
                                      QStringLiteral("c"), QStringLiteral("hidden1"),
                                      QStringLiteral("hidden2")}));
    }

    void newlyCreatedCategoryAppearsImmediatelyAboveMenuCategory()
    {
        const QStringList before {QStringLiteral("favorites"),
                                  QStringLiteral("channels"),
                                  QStringLiteral("direct_messages")};
        QCOMPARE(sidebarCategoryOrderBefore(before,
                    QStringLiteral("new"), QStringLiteral("channels")),
                 (QStringList {QStringLiteral("favorites"),
                               QStringLiteral("new"),
                               QStringLiteral("channels"),
                               QStringLiteral("direct_messages")}));
        QCOMPARE(sidebarCategoryOrderBefore(before,
                    QStringLiteral("new"), QStringLiteral("favorites")),
                 (QStringList {QStringLiteral("new"),
                               QStringLiteral("favorites"),
                               QStringLiteral("channels"),
                               QStringLiteral("direct_messages")}));
        QCOMPARE(sidebarCategoryOrderBefore(before,
                    QStringLiteral("new"), QStringLiteral("direct_messages")),
                 (QStringList {QStringLiteral("favorites"),
                               QStringLiteral("channels"),
                               QStringLiteral("new"),
                               QStringLiteral("direct_messages")}));
    }

    void categoryInsertionPreservesAllExistingPositionsAndMembership()
    {
        const QStringList serverOrder {
            QStringLiteral("favorites"), QStringLiteral("new"),
            QStringLiteral("channels"), QStringLiteral("direct_messages"),
        };
        // The server may already include a newly created category at the end.
        QCOMPARE(sidebarCategoryOrderBefore(serverOrder,
                    QStringLiteral("new"), QStringLiteral("channels")),
                 serverOrder);
        QCOMPARE(sidebarCategoryOrderBefore(
                    {QStringLiteral("favorites"), QStringLiteral("channels")},
                    QStringLiteral("new"), QStringLiteral("missing")),
                 (QStringList {QStringLiteral("favorites"),
                               QStringLiteral("channels"),
                               QStringLiteral("new")}));
        QCOMPARE(sidebarCategoryOrderBefore(serverOrder,
                    QString(), QStringLiteral("channels")),
                 serverOrder);
    }

    void unknownAndDuplicateVisibleIdsCannotCorruptMembership()
    {
        QCOMPARE(sidebarManualOrder(
            {QStringLiteral("b"), QStringLiteral("a"), QStringLiteral("c")},
            {QStringLiteral("a"), QStringLiteral("foreign"),
             QStringLiteral("a"), QStringLiteral("c")}),
            (QStringList {QStringLiteral("a"), QStringLiteral("c"),
                          QStringLiteral("b")}));
    }
};

QTEST_MAIN(SidebarManualOrderTest)
#include "SidebarManualOrderTest.moc"
