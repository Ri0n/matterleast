#include <QtTest>
#include <QAbstractItemModelTester>

#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarTreeModel.h"
#include "channel-tree/SidebarQueueRows.h"
#include "channel-tree/SidebarDeferredChanges.h"
#include "channel-tree/SidebarTeamReconcile.h"
#include "channel-tree/VirtualDestinationBlock.h"

using namespace Mattermost;

class SidebarTreeModelTest : public QObject
{
    Q_OBJECT
private slots:
    void teamRowsAreBornScopedAndKeepIdentityOnRename()
    {
        SidebarTreeModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const QString a = QStringLiteral("a"), b = QStringLiteral("b"), id = QStringLiteral("same");
        reconcileSidebarAccountRoots(model, {a, b}, {}, QStringLiteral("Shared"));
        const auto first = ensureSidebarTeam(model, a, id, QStringLiteral("Team A"));
        const auto second = ensureSidebarTeam(model, b, id, QStringLiteral("Team B"));
        QVERIFY(first.second && second.second);
        QVERIFY(first.first && second.first && first.first != second.first);
        QCOMPARE(first.first->parentNode(), sidebarAccountRoot(model, a));
        QCOMPARE(second.first->parentNode(), sidebarAccountRoot(model, b));
        QCOMPARE(model.teamRows().value({a, id}), first.first);
        QCOMPARE(model.teamRows().value({b, id}), second.first);
        const QPersistentModelIndex retained(model.indexForNode(first.first));
        const auto renamed = ensureSidebarTeam(model, a, id, QStringLiteral("Renamed"));
        QVERIFY(!renamed.second);
        QCOMPARE(renamed.first, first.first);
        QCOMPARE(retained.data(Qt::DisplayRole).toString(), QStringLiteral("Renamed"));
        QVERIFY(!ensureSidebarTeam(model, {}, id, QString()).first);
    }

    void deferredSidebarChangesCoalesceByAccountAndKeepNavigationOrder()
    {
        SidebarDeferredChanges changes;
        const SidebarDeferredChanges::ScopedId a{QStringLiteral("a"), QStringLiteral("same")};
        const SidebarDeferredChanges::ScopedId b{QStringLiteral("b"), QStringLiteral("same")};
        changes.reconcileTeam(a);
        changes.reconcileTeam(a, true);
        changes.reconcileTeam(a);
        changes.reconcileTeam(b);
        changes.openChannel(a);
        changes.openChannel(b);
        changes.openChannel(a);
        changes.accountSnapshots.insert(a.first);
        changes.channelLeaves.insert(a);
        changes.teamRefreshes.insert(b);
        changes.mergedRefresh = true;
        auto pending = changes.take();
        QVERIFY(changes.teamReconciles.isEmpty());
        QVERIFY(changes.channelOpens.isEmpty());
        QVERIFY(!changes.mergedRefresh);
        QVERIFY(pending.teamReconciles.value(a));
        QCOMPARE(pending.channelOpens, (QList<SidebarDeferredChanges::ScopedId>{b, a}));
        pending.discardAccount(a.first);
        QVERIFY(pending.accountSnapshots.isEmpty());
        QVERIFY(pending.channelLeaves.isEmpty());
        QVERIFY(!pending.teamReconciles.contains(a));
        QVERIFY(pending.teamReconciles.contains(b));
        QCOMPARE(pending.channelOpens, QList<SidebarDeferredChanges::ScopedId>{b});
        QVERIFY(pending.teamRefreshes.contains(b));
        QVERIFY(pending.mergedRefresh);
    }

    void flatQueuePreservesIndexesOnReorderAndRetiresMissingRows()
    {
        SidebarTreeModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto initialize = [](const QString& id) {
            return [id](SidebarTreeNode& row) {
                row.setData(SidebarItem::KindRole, SidebarItem::Channel);
                row.setData(SidebarItem::AccountIdRole, id);
                row.setData(SidebarItem::IdRole, QStringLiteral("same"));
                row.setText(id);
            };
        };
        int inserted = 0;
        connect(&model, &QAbstractItemModel::rowsInserted, &model,
            [&](const QModelIndex& parent, int first, int) {
                const auto index = model.index(first, 0, parent);
                QVERIFY(!index.data(SidebarItem::AccountIdRole).toString().isEmpty());
                QCOMPARE(index.data(SidebarItem::IdRole).toString(), QStringLiteral("same"));
                ++inserted;
            });
        SidebarQueueRows initial(model, {QStringLiteral("a"), QStringLiteral("b")});
        auto* a = initial.place(QStringLiteral("a"), 0, initialize(QStringLiteral("a")));
        auto* b = initial.place(QStringLiteral("b"), 1, initialize(QStringLiteral("b")));
        QCOMPARE(inserted, 2);
        const QPersistentModelIndex retained(model.indexForNode(a));
        const QPersistentModelIndex retired(model.indexForNode(b));
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        SidebarQueueRows reordered(model, {QStringLiteral("a"), QStringLiteral("b")});
        QCOMPARE(reordered.place(QStringLiteral("b"), 0, initialize(QStringLiteral("b"))), b);
        QCOMPARE(reordered.place(QStringLiteral("a"), 1, initialize(QStringLiteral("a"))), a);
        QCOMPARE(moves.count(), 1);
        QCOMPARE(retained.row(), 1);
        QCOMPARE(model.node(retained), a);
        SidebarQueueRows reduced(model, {QStringLiteral("a")});
        QCOMPARE(reduced.place(QStringLiteral("a"), 0, initialize(QStringLiteral("a"))), a);
        QVERIFY(!retired.isValid());
        QCOMPARE(retained.row(), 0);
        QCOMPARE(resets.count(), 0);
    }

    void occurrenceIndexesFollowIdentityAndLifetime()
    {
        SidebarTreeModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const SidebarTreeModel::ScopedId a{QStringLiteral("a"), QStringLiteral("same")};
        const SidebarTreeModel::ScopedId b{QStringLiteral("b"), QStringLiteral("same")};
        auto* team = model.rootNode()->appendChild();
        team->setData(SidebarItem::KindRole, SidebarItem::Team);
        team->setData(SidebarItem::IdRole, QStringLiteral("team"));
        team->setData(SidebarItem::AccountIdRole, a.first);
        QCOMPARE(model.teamRows().value({a.first, QStringLiteral("team")}), team);
        const auto makeChannel = [&](const QString& account) {
            auto* row = team->appendChild();
            row->setData(SidebarItem::KindRole, SidebarItem::Channel);
            row->setData(SidebarItem::IdRole, a.second);
            row->setData(SidebarItem::AccountIdRole, account);
            return row;
        };
        auto* first = makeChannel(a.first);
        auto* duplicate = makeChannel(a.first);
        auto* foreign = makeChannel(b.first);
        QCOMPARE(model.channelRows().value(a), (QList<SidebarTreeNode*>{first, duplicate}));
        QCOMPARE(model.channelRows().value(b), QList<SidebarTreeNode*>{foreign});
        model.setChannelRole(a, SidebarItem::UnreadRole, true);
        QVERIFY(first->data(SidebarItem::UnreadRole).toBool());
        QVERIFY(duplicate->data(SidebarItem::UnreadRole).toBool());
        QVERIFY(!foreign->data(SidebarItem::UnreadRole).toBool());

        foreign->setData(SidebarItem::AccountIdRole, a.first);
        QVERIFY(!model.channelRows().contains(b));
        QCOMPARE(model.channelRows().value(a).size(), 3);
        foreign->setData(SidebarItem::KindRole, SidebarItem::Category);
        QCOMPARE(model.channelRows().value(a).size(), 2);
        auto* branch = model.rootNode()->appendChild();
        QVERIFY(branch->addChild(duplicate));
        QCOMPARE(model.channelRows().value(a), (QList<SidebarTreeNode*>{first, duplicate}));
        const auto detached = model.rootNode()->takeChild(0);
        QCOMPARE(detached, team);
        QVERIFY(model.teamRows().isEmpty());
        QCOMPARE(model.channelRows().value(a), QList<SidebarTreeNode*>{duplicate});
        QVERIFY(model.rootNode()->addChild(detached));
        QCOMPARE(model.channelRows().value(a), (QList<SidebarTreeNode*>{duplicate, first}));
        delete detached;
        delete branch;
        QVERIFY(model.channelRows().isEmpty());
        QVERIFY(model.teamRows().isEmpty());
    }

    void accountGroupingAndMergedConversationsKeepStableOccurrences()
    {
        SidebarTreeModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        const QString a = QStringLiteral("a");
        const QString b = QStringLiteral("b");
        const QString channelId = QStringLiteral("same-id");
        const auto addTeam = [&](const QString& account, const QString& id) {
            auto* team = new SidebarTreeNode;
            team->setData(SidebarItem::KindRole, SidebarItem::Team);
            team->setData(SidebarItem::AccountIdRole, account);
            team->setData(SidebarItem::IdRole, id);
            model.rootNode()->addChild(team);
            return team;
        };
        auto* a1 = addTeam(a, QStringLiteral("a1"));
        auto* b1 = addTeam(b, QStringLiteral("b1"));
        auto* a2 = addTeam(a, QStringLiteral("a2"));
        const QPersistentModelIndex a1Index(model.indexForNode(a1));
        const QPersistentModelIndex b1Index(model.indexForNode(b1));
        auto groups = reconcileSidebarAccountRoots(model, {a, b},
            {{a, QStringLiteral("Alpha")}, {b, QStringLiteral("Beta")}},
            QStringLiteral("Direct Messages"));
        QCOMPARE(groups.created.size(), 3);
        QCOMPARE(sidebarAccountRoot(model, a)->childNode(0), a1);
        QCOMPARE(sidebarAccountRoot(model, a)->childNode(1), a2);
        QCOMPARE(sidebarAccountRoot(model, b)->childNode(0), b1);
        QCOMPARE(model.node(a1Index), a1);
        QCOMPARE(model.node(b1Index), b1);
        auto* shared = groups.sharedConversations;
        QVERIFY(shared);
        const QPersistentModelIndex sharedIndex(model.indexForNode(shared));
        updateSidebarAccountLabels(model, {{a, QStringLiteral("Renamed")}});
        QCOMPARE(sidebarAccountRoot(model, a)->text(), QStringLiteral("Renamed"));
        QCOMPARE(sidebarAccountRoot(model, b)->text(), b);

        SidebarChannelData zebra;
        zebra.label = QStringLiteral("Zebra");
        zebra.unread = true;
        SidebarChannelData alpha;
        alpha.label = QStringLiteral("Alpha");
        QVector<SidebarMergedConversation> desired{
            {a, channelId, 300, zebra}, {b, channelId, 100, alpha}
        };
        const auto initial = reconcileSidebarMergedConversations(*shared, desired, false);
        QCOMPARE(initial.created.size(), 2);
        auto* zebraNode = shared->childNode(0);
        auto* alphaNode = shared->childNode(1);
        const QPersistentModelIndex zebraIndex(model.indexForNode(zebraNode));
        const QPersistentModelIndex alphaIndex(model.indexForNode(alphaNode));
        QCOMPARE(zebraIndex.data(SidebarItem::AccountIdRole).toString(), a);
        QCOMPARE(alphaIndex.data(SidebarItem::AccountIdRole).toString(), b);
        QVERIFY(zebraIndex.data(SidebarItem::UnreadRole).toBool());
        QVERIFY(!alphaIndex.data(SidebarItem::UnreadRole).toBool());
        QVERIFY(!(zebraNode->flags() & Qt::ItemIsDragEnabled));

        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        const auto sorted = reconcileSidebarMergedConversations(*shared, desired, true);
        QVERIFY(sorted.created.isEmpty());
        QCOMPARE(moves.count(), 1);
        QCOMPARE(shared->childNode(0), alphaNode);
        QCOMPARE(shared->childNode(1), zebraNode);
        QCOMPARE(model.node(zebraIndex), zebraNode);
        QCOMPARE(model.node(alphaIndex), alphaNode);
        desired.removeLast();
        reconcileSidebarMergedConversations(*shared, desired, true);
        QVERIFY(!model.channelRows().contains({b, channelId}));
        QVERIFY(!alphaIndex.isValid());
        QVERIFY(zebraIndex.isValid());

        // Switching merged account order keeps the shared occurrence and
        // each team's persistent index; returning to singleton retires it.
        auto reordered = reconcileSidebarAccountRoots(model, {b, a}, {},
            QStringLiteral("Direct Messages"));
        QCOMPARE(reordered.sharedConversations, shared);
        QVERIFY(sharedIndex.isValid());
        QVERIFY(zebraIndex.isValid());
        QCOMPARE(model.node(a1Index), a1);
        QCOMPARE(model.node(b1Index), b1);
        const auto singleton = reconcileSidebarAccountRoots(model, {a}, {},
            QStringLiteral("Direct Messages"));
        QVERIFY(!singleton.sharedConversations);
        QVERIFY(!sharedIndex.isValid());
        QVERIFY(!zebraIndex.isValid());
        QVERIFY(model.channelRows().isEmpty());
        QVERIFY(a1Index.isValid() && b1Index.isValid());
        QVERIFY(!a1->parentNode() && !b1->parentNode() && !a2->parentNode());
        QVERIFY(model.rootNode()->indexOfChild(a1) < model.rootNode()->indexOfChild(a2));
        QCOMPARE(resets.count(), 0);
    }

    void mergedProjectionPreservesFavoriteAndCustomConversations()
    {
        SidebarTeamState state;
        const QString favorite = QStringLiteral("favorites");
        const QString custom = QStringLiteral("custom");
        const QString direct = QStringLiteral("direct_messages");
        const QString channels = QStringLiteral("channels");
        const QString dm = QStringLiteral("favorite-dm");
        const QString gm = QStringLiteral("favorite-gm");
        const QString regular = QStringLiteral("regular-dm");
        const QString self = QStringLiteral("self");
        const QString channel = QStringLiteral("public-channel");
        const QString customDm = QStringLiteral("custom-dm");
        const auto add = [&](const QString& id, const QStringList& ids) {
            SidebarCategory category;
            category.id = id;
            category.type = id;
            category.channelIds = ids;
            state.categories.insert(id, category);
            state.order.append(id);
        };
        add(favorite, {dm, gm, channel, self});
        add(custom, {customDm});
        add(channels, {channel});
        add(direct, {regular});
        const auto visible = [&](const SidebarCategory& category, bool) {
            return category.channelIds;
        };
        const auto isDirect = [&](const QString& id) { return id != channel; };
        for (const bool searching : {false, true}) {
            const auto single = projectSidebarTeam(state, false, searching, self, visible, isDirect);
            const auto merged = projectSidebarTeam(state, true, searching, self, visible, isDirect);
            QCOMPARE(merged.categoryOrder, (QStringList{favorite, custom, channels}));
            QCOMPARE(merged.channelIds.value(favorite), (QStringList{dm, gm, channel}));
            QCOMPARE(merged.channelIds.value(custom), (QStringList{customDm}));
            QCOMPARE(merged.channelIds.value(channels), (QStringList{channel}));
            QCOMPARE(merged.channelIds.value(favorite), single.channelIds.value(favorite));
            QCOMPARE(merged.channelIds.value(custom), single.channelIds.value(custom));
            QVERIFY(single.categoryOrder.contains(direct));
        }
    }

    void teamProjectionReconcilesTheActualHeadlessTree()
    {
        SidebarTreeModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        auto* team = new SidebarTreeNode;
        team->setData(SidebarItem::KindRole, SidebarItem::Team);
        team->setData(SidebarItem::AccountIdRole, QStringLiteral("a"));
        team->setData(SidebarItem::TeamIdRole, QStringLiteral("team"));
        model.rootNode()->addChild(team);

        SidebarTeamState state;
        SidebarCategory favorite;
        favorite.id = QStringLiteral("favorites");
        favorite.type = QStringLiteral("favorites");
        SidebarCategory direct;
        direct.id = QStringLiteral("dm");
        direct.type = QStringLiteral("direct_messages");
        direct.collapsed = true;
        state.categories.insert(favorite.id, favorite);
        state.categories.insert(direct.id, direct);
        state.order = QStringList{favorite.id, direct.id};

        SidebarTeamProjection projection;
        projection.categoryOrder = state.order;
        const QString channelId = QStringLiteral("channel");
        projection.channelIds.insert(direct.id, QStringList{channelId});
        SidebarTeamReconcileInput input;
        input.destinationLabels.insert(SidebarItem::PersonalDestination, QStringLiteral("Personal"));
        input.personalChannelId = QStringLiteral("self");
        SidebarChannelData data;
        data.label = QStringLiteral("Alice");
        data.type = 2;
        data.user = {QStringLiteral("alice"), QStringLiteral("online"), QStringLiteral("coffee"), QStringLiteral("Break")};
        data.unread = true;
        input.channel = [&](const QString& id) -> std::optional<SidebarChannelData> {
            return id == channelId ? std::optional<SidebarChannelData>(data) : std::nullopt;
        };
        const auto reconcile = [&] {
            return reconcileSidebarTeam(*team, state, projection, input);
        };

        const auto initial = reconcile();
        QCOMPARE(initial.created.size(), VirtualDestinationBlock::size() + 3);
        QCOMPARE(team->childCount(), VirtualDestinationBlock::size() + 2);
        auto* personal = team->childNode(0);
        auto* favoriteNode = team->childNode(VirtualDestinationBlock::size());
        auto* directNode = team->childNode(VirtualDestinationBlock::size() + 1);
        auto* channel = directNode->childNode(0);
        QVERIFY(channel);
        const QPersistentModelIndex index(model.indexForNode(channel));
        QCOMPARE(index.data(SidebarItem::ChannelIdRole).toString(), channelId);
        QCOMPARE(index.data(SidebarItem::UserIdRole).toString(), QStringLiteral("alice"));
        QCOMPARE(index.data(SidebarItem::CustomStatusNameRole).toString(), QStringLiteral("coffee"));
        QCOMPARE(model.roleNames().value(SidebarItem::CustomStatusTextRole), QByteArray("customStatusText"));
        QVERIFY(index.data(SidebarItem::UnreadRole).toBool());
        QCOMPARE(index.data(SidebarItem::AccountIdRole).toString(), QStringLiteral("a"));
        QCOMPARE(index.data(SidebarItem::TeamIdRole).toString(), QStringLiteral("team"));
        QCOMPARE(personal->data(SidebarItem::ChannelIdRole).toString(), QStringLiteral("self"));
        QVERIFY(directNode->data(SidebarItem::CategoryCollapsedRole).toBool());

        QSignalSpy inserts(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removes(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        QVERIFY(reconcile().created.isEmpty());
        QCOMPARE(inserts.count(), 0);
        QCOMPARE(removes.count(), 0);
        QCOMPARE(changed.count(), 0);

        input.savedSearches.append(qMakePair(QStringLiteral("local-search"), QStringLiteral("Search A")));
        QCOMPARE(reconcile().created.size(), 1);
        auto* shortcut = favoriteNode->childNode(0);
        QVERIFY(shortcut);
        const QPersistentModelIndex shortcutIndex(model.indexForNode(shortcut));
        QCOMPARE(shortcut->data(SidebarItem::DestinationRole).toInt(), int(SidebarItem::SavedSearchDestination));
        QVERIFY(!(shortcut->flags() & Qt::ItemIsDragEnabled));
        input.savedSearches[0].second = QStringLiteral("Search B");
        QVERIFY(reconcile().created.isEmpty());
        QCOMPARE(shortcutIndex.data().toString(), QStringLiteral("Search B"));
        input.savedSearches.clear();
        reconcile();
        QVERIFY(!shortcutIndex.isValid());
        QCOMPARE(inserts.count(), 1);
        QCOMPARE(removes.count(), 1);
        QCOMPARE(moves.count(), 0);
        inserts.clear();
        removes.clear();
        changed.clear();

        // Keep a filtered occurrence alive; the frontend controls visibility.
        projection.searchMatches.insert(direct.id, QSet<QString>{});
        auto filtered = reconcile();
        QVERIFY(filtered.searchVisibilityChanged.contains(channel));
        QVERIFY(index.data(SidebarItem::ConversationSearchExcludedRole).toBool());
        projection.searchMatches.clear();

        // A server category move and channel conversion preserve the same body
        // of model data and persistent occurrence index.
        projection.channelIds[direct.id].clear();
        projection.channelIds[favorite.id] = QStringList{channelId};
        data.type = 1;
        data.muted = true;
        data.label = QStringLiteral("Private channel");
        const auto moved = reconcile();
        QVERIFY(moved.created.isEmpty());
        QCOMPARE(index.data(SidebarItem::ChannelTypeRole).toInt(), data.type);
        bool typeRoleChanged = false;
        for (const auto& emission : changed) {
            if (emission.at(2).value<QVector<int>>().contains(SidebarItem::ChannelTypeRole))
                typeRoleChanged = true;
        }
        QVERIFY(typeRoleChanged);
        QVERIFY(moved.searchVisibilityChanged.contains(channel));
        QCOMPARE(index.parent(), model.indexForNode(favoriteNode));
        QCOMPARE(model.node(index), channel);
        QVERIFY(!index.data(SidebarItem::ConversationSearchExcludedRole).toBool());
        QVERIFY(index.data(SidebarItem::MutedRole).toBool());
        QCOMPARE(index.data(Qt::DisplayRole).toString(), data.label);
        QCOMPARE(moves.count(), 1);
        QCOMPARE(inserts.count(), 0);
        QCOMPARE(removes.count(), 0);
        QCOMPARE(model.channelRows().value({QStringLiteral("a"), channelId}).size(), 1);

        // Remove the old category, then retire the final channel occurrence.
        projection.categoryOrder.removeAll(direct.id);
        reconcile();
        QVERIFY(index.isValid());
        QCOMPARE(removes.count(), 1);
        projection.channelIds[favorite.id].clear();
        reconcile();
        QVERIFY(!index.isValid());
        QCOMPARE(removes.count(), 2);
        QVERIFY(model.channelRows().isEmpty());
        QCOMPARE(team->childNode(0), personal);
        QCOMPARE(resets.count(), 0);
    }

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
