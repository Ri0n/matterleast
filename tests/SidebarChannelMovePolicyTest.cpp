#include <QtTest>

#include "backend/DirectConversationSidebarPolicy.h"
#include "channel-tree/SidebarChannelMovePolicy.h"

using namespace Mattermost;

class SidebarChannelMovePolicyTest : public QObject
{
    Q_OBJECT
private slots:
    void teamProjectionPreservesOrderingSearchAndMergedMembership()
    {
        SidebarTeamState state;
        const auto category = [&state](const QString& id, const QString& type,
                                      const QStringList& channels) {
            SidebarCategory entry;
            entry.id = id;
            entry.type = type;
            entry.channelIds = channels;
            state.categories.insert(id, entry);
        };
        category("favorites", "favorites", {"self", "dm", "c"});
        category("channels", "channels", {"c", "b"});
        category("direct", "direct_messages", {"dm", "old"});
        state.order = QStringList{"favorites", "missing", "direct", "channels", "direct"};
        const auto visible = [](const SidebarCategory& entry, bool applySearch) {
            if (applySearch && entry.type == QLatin1String("direct_messages"))
                return QStringList{"dm"};
            return entry.channelIds;
        };
        const auto isDirect = [](const QString& id) {
            return id == QLatin1String("dm") || id == QLatin1String("old")
                || id == QLatin1String("self");
        };
        const auto single = projectSidebarTeam(state, false, true, "self", visible, isDirect);
        QCOMPARE(single.categoryOrder, (QStringList{"favorites", "direct", "channels"}));
        QCOMPARE(single.channelIds.value("favorites"), (QStringList{"dm", "c"}));
        QCOMPARE(single.channelIds.value("direct"), (QStringList{"dm", "old"}));
        QCOMPARE(single.searchMatches.value("direct"), (QSet<QString>{"dm"}));
        QCOMPARE(single.channelIds.value("channels"), (QStringList{"c", "b"}));

        const auto merged = projectSidebarTeam(state, true, false, "self",
            [](const SidebarCategory& entry, bool) { return entry.channelIds; }, isDirect);
        QCOMPARE(merged.categoryOrder, (QStringList{"favorites", "channels"}));
        QCOMPARE(merged.channelIds.value("favorites"), (QStringList{"dm", "c"}));
        QVERIFY(merged.channelIds.value("direct").isEmpty());
        QVERIFY(merged.searchMatches.isEmpty());
        QCOMPARE(state.category("favorites")->channelIds, (QStringList{"self", "dm", "c"}));
    }

    void favoritesAreAValidMoveDestinationFromAnyConversation()
    {
        for (const QString& source : {QStringLiteral("channels"),
                                      QStringLiteral("direct_messages"),
                                      QStringLiteral("my_custom")}) {
            QVERIFY(sidebarCategoryIsMoveTarget(
                QStringLiteral("favorites"), QStringLiteral("favorites_id"), source));
        }
        QVERIFY(sidebarCategoryIsMoveTarget(
            QStringLiteral("custom"), QStringLiteral("another_custom"),
            QStringLiteral("favorites_id")));
        QVERIFY(!sidebarCategoryIsMoveTarget(
            QStringLiteral("favorites"), QStringLiteral("favorites_id"),
            QStringLiteral("favorites_id")));
        QVERIFY(!sidebarCategoryIsMoveTarget(
            QStringLiteral("channels"), QStringLiteral("channels_id"),
            QStringLiteral("my_custom")));
        QVERIFY(!sidebarCategoryIsMoveTarget(
            QStringLiteral("direct_messages"), QStringLiteral("direct_id"),
            QStringLiteral("my_custom")));
        QVERIFY(!sidebarCategoryIsMoveTarget(
            QStringLiteral("favorites"), QString(), QStringLiteral("channels")));
    }

    void reordersBySemanticChannelIdentity()
    {
        QStringList ids {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")};
        QVERIFY(reorderSidebarChannel(ids, QStringLiteral("c"), QStringLiteral("a"), false));
        QCOMPARE(ids, QStringList({QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("b")}));
    }

    void reordersAfterTarget()
    {
        QStringList ids {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")};
        QVERIFY(reorderSidebarChannel(ids, QStringLiteral("a"), QStringLiteral("b"), true));
        QCOMPARE(ids, QStringList({QStringLiteral("b"), QStringLiteral("a"), QStringLiteral("c")}));
    }

    void adjacentChannelBoundariesAreNoOps()
    {
        const QStringList original {QStringLiteral("a"), QStringLiteral("b"),
                                    QStringLiteral("c")};

        QStringList afterPrevious = original;
        QVERIFY(!reorderSidebarChannel(afterPrevious, QStringLiteral("b"),
                                       QStringLiteral("a"), true));
        QCOMPARE(afterPrevious, original);

        QStringList beforeNext = original;
        QVERIFY(!reorderSidebarChannel(beforeNext, QStringLiteral("b"),
                                       QStringLiteral("c"), false));
        QCOMPARE(beforeNext, original);
    }

    void reordersCategoriesBeforeTarget()
    {
        QStringList ids {QStringLiteral("favorites"), QStringLiteral("channels"),
                         QStringLiteral("direct")};
        QVERIFY(reorderSidebarCategory(ids, QStringLiteral("direct"),
                                       QStringLiteral("channels"), false));
        QCOMPARE(ids, QStringList({QStringLiteral("favorites"), QStringLiteral("direct"),
                                  QStringLiteral("channels")}));
    }

    void reordersCategoriesAfterTarget()
    {
        QStringList ids {QStringLiteral("favorites"), QStringLiteral("channels"),
                         QStringLiteral("direct")};
        QVERIFY(reorderSidebarCategory(ids, QStringLiteral("favorites"),
                                       QStringLiteral("channels"), true));
        QCOMPARE(ids, QStringList({QStringLiteral("channels"), QStringLiteral("favorites"),
                                  QStringLiteral("direct")}));
    }

    void adjacentCategoryBoundariesAreNoOps()
    {
        const QStringList original {QStringLiteral("favorites"), QStringLiteral("channels"),
                                    QStringLiteral("direct")};

        QStringList afterPrevious = original;
        QVERIFY(!reorderSidebarCategory(afterPrevious, QStringLiteral("channels"),
                                        QStringLiteral("favorites"), true));
        QCOMPARE(afterPrevious, original);

        QStringList beforeNext = original;
        QVERIFY(!reorderSidebarCategory(beforeNext, QStringLiteral("channels"),
                                        QStringLiteral("direct"), false));
        QCOMPARE(beforeNext, original);
    }

    void movesBetweenCategoriesWithoutDuplicates()
    {
        QStringList source {QStringLiteral("a"), QStringLiteral("b")};
        QStringList target {QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("d")};
        QVERIFY(moveSidebarChannel(source, target, QStringLiteral("a"), QStringLiteral("d"), false));
        QCOMPARE(source, QStringList({QStringLiteral("b")}));
        QCOMPARE(target, QStringList({QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("d")}));
    }

    void categoryHeaderDropAppends()
    {
        QStringList source {QStringLiteral("a"), QStringLiteral("b")};
        QStringList target {QStringLiteral("c"), QStringLiteral("d")};
        QVERIFY(moveSidebarChannel(source, target, QStringLiteral("a")));
        QCOMPARE(source, QStringList({QStringLiteral("b")}));
        QCOMPARE(target, QStringList({QStringLiteral("c"), QStringLiteral("d"), QStringLiteral("a")}));
    }

    void extractsDirectPeerPreferenceKey()
    {
        QCOMPARE(directConversationPeerUserId(QStringLiteral("me"),
                                              QStringLiteral("me__peer")),
                 QStringLiteral("peer"));
        QCOMPARE(directConversationPeerUserId(QStringLiteral("me"),
                                              QStringLiteral("peer__me")),
                 QStringLiteral("peer"));
        QCOMPARE(directConversationPeerUserId(QStringLiteral("me"),
                                              QStringLiteral("me__me")),
                 QStringLiteral("me"));
        QVERIFY(directConversationPeerUserId(QStringLiteral("me"),
                                             QStringLiteral("other__peer")).isEmpty());
        QVERIFY(directConversationPeerUserId(QStringLiteral("me"),
                                             QStringLiteral("malformed")).isEmpty());
        QVERIFY(directConversationPeerUserId(QStringLiteral("me"),
                                             QStringLiteral("me__")).isEmpty());
        QVERIFY(directConversationPeerUserId(QStringLiteral("me"),
                                             QStringLiteral("me__peer__other")).isEmpty());
    }

    void promotesRealtimeConversationWithoutDuplicates()
    {
        QStringList ids {QStringLiteral("old"), QStringLiteral("active"),
                         QStringLiteral("older"), QStringLiteral("active")};
        QVERIFY(promoteSidebarConversation(ids, QStringLiteral("active")));
        QCOMPARE(ids, QStringList({QStringLiteral("active"), QStringLiteral("old"),
                                  QStringLiteral("older")}));
        QVERIFY(!promoteSidebarConversation(ids, QStringLiteral("active")));

        QVERIFY(promoteSidebarConversation(ids, QStringLiteral("new")));
        QCOMPARE(ids, QStringList({QStringLiteral("new"), QStringLiteral("active"),
                                  QStringLiteral("old"), QStringLiteral("older")}));
        QVERIFY(!promoteSidebarConversation(ids, QString()));
    }
};

QTEST_APPLESS_MAIN(SidebarChannelMovePolicyTest)
#include "SidebarChannelMovePolicyTest.moc"
