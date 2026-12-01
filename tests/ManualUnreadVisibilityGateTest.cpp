#include <QtTest>

#include "chat-area/ManualUnreadVisibilityGate.h"
#include "chat-area/TimelineReadState.h"
#include "chat-area/TimelineNavigationState.h"

using namespace Mattermost;

class ManualUnreadVisibilityGateTest : public QObject
{
    Q_OBJECT

private slots:
    void visibleMarkRequiresExitAndReentry()
    {
        ManualUnreadVisibilityGate gate;
        gate.markUnread(QStringLiteral("post"), true);

        QVERIFY(gate.update(true));
        QVERIFY(gate.update(true));
        QVERIFY(gate.update(false));
        QCOMPARE(gate.phase(), ManualUnreadVisibilityGate::Phase::WaitForEntry);
        QVERIFY(gate.update(false));
        QVERIFY(!gate.update(true));
        QVERIFY(!gate.active());
    }

    void highWaterOnlyAfterExitAndReleasedByIdentity()
    {
        using Position = ManualUnreadVisibilityGate::Position;
        ManualUnreadVisibilityGate gate;
        const Position marker{QStringLiteral("marker"), 100};
        const Position newer{QStringLiteral("newer"), 200};
        const Position latest{QStringLiteral("z"), 200};
        gate.markUnread(marker.postId, true);
        auto result = gate.observe(true, marker, newer);
        QVERIFY(result.blocked);
        QVERIFY(result.highWaterPostId.isEmpty());
        result = gate.observe(false, marker, newer);
        QVERIFY(result.blocked);
        QCOMPARE(result.highWaterPostId, newer.postId);
        result = gate.observe(false, marker, latest);
        QCOMPARE(result.highWaterPostId, latest.postId);
        result = gate.observe(false, marker, newer);
        QCOMPARE(result.highWaterPostId, latest.postId);
        result = gate.observe(true, marker, marker);
        QVERIFY(!result.blocked);
        QCOMPARE(result.highWaterPostId, latest.postId);
        QVERIFY(!gate.active());
        QVERIFY(gate.observe(true, marker, marker).highWaterPostId.isEmpty());
    }

    void newMarkerInvalidatesPreviousHighWater()
    {
        ManualUnreadVisibilityGate gate;
        const ManualUnreadVisibilityGate::Position marker{QStringLiteral("marker"), 100};
        const ManualUnreadVisibilityGate::Position newer{QStringLiteral("newer"), 200};
        gate.markUnread(marker.postId, true);
        QVERIFY(!gate.observe(false, marker, newer).highWaterPostId.isEmpty());
        gate.markUnread(QStringLiteral("other"), false);
        const auto hidden = gate.observe(false, marker, newer);
        QVERIFY(hidden.blocked);
        QVERIFY(hidden.highWaterPostId.isEmpty());
        const auto released = gate.observe(true, marker, newer);
        QVERIFY(!released.blocked);
        QVERIFY(released.highWaterPostId.isEmpty());
    }

    void checkpointCoalescesObservationsAndFencesLateCompletion()
    {
        using Completion = TimelineReadState::Completion;
        TimelineReadState state;
        QVERIFY(!state.canCheckpoint());
        state.observe({QStringLiteral("a"), 100});
        QVERIFY(state.shouldQueue(100, true, false));
        QVERIFY(!state.shouldQueue(100, true, true));
        QVERIFY(!state.shouldQueue(100, false, false));
        const auto first = state.beginCheckpoint();
        QVERIFY(first);
        QCOMPARE(first->position.createAt, quint64(100));
        QVERIFY(!state.beginCheckpoint());
        state.observe({QStringLiteral("b"), 200});
        state.observe({QStringLiteral("older"), 50});
        QCOMPARE(state.observed().postId, QStringLiteral("b"));
        QCOMPARE(state.complete(*first, true), Completion::Retry);
        QVERIFY(state.canCheckpoint());
        const auto second = state.beginCheckpoint();
        QVERIFY(second);
        QCOMPARE(state.complete(*first, true), Completion::Ignored);
        QCOMPARE(state.complete(*second, false), Completion::Retry);
        const auto retry = state.beginCheckpoint();
        QVERIFY(retry);
        state.reject(*retry);
        QVERIFY(state.canCheckpoint());
        const auto accepted = state.beginCheckpoint();
        QVERIFY(accepted);
        QCOMPARE(state.complete(*retry, true), Completion::Ignored);
        QCOMPARE(state.complete(*accepted, true), Completion::Settled);
        QVERIFY(!state.canCheckpoint());
        state.observe({QStringLiteral("z"), 200});
        QCOMPARE(state.observed().postId, QStringLiteral("z"));
        QVERIFY(!state.canCheckpoint()); // Server checkpoint is timestamp based.
    }

    void unreadRewindInvalidatesCheckpointAndShortcut()
    {
        using Completion = TimelineReadState::Completion;
        TimelineReadState state;
        state.observe({QStringLiteral("old"), 100});
        state.consumeUnreadHead(true);
        QVERIFY(state.skipUnreadHead());
        state.upwardScroll();
        QVERIFY(!state.skipUnreadHead());
        const auto old = state.beginCheckpoint();
        QVERIFY(old);
        const auto revision = state.markerRevision();
        state.markUnread(QStringLiteral("marker"), true);
        QVERIFY(state.markerRevision() != revision);
        QVERIFY(state.observed().postId.isEmpty());
        state.observe({QStringLiteral("blocked"), 200});
        QVERIFY(state.observed().postId.isEmpty());
        state.consumeUnreadHead(true);
        QVERIFY(!state.skipUnreadHead());
        QCOMPARE(state.complete(*old, true), Completion::Ignored);
        QVERIFY(!state.beginCheckpoint());
        QVERIFY(state.gate().update(false));
        QVERIFY(!state.gate().update(true));
        state.releaseMarker();
        state.observe({QStringLiteral("marker"), 20});
        const auto fresh = state.beginCheckpoint();
        QVERIFY(fresh);
        QCOMPARE(fresh->position.createAt, quint64(20));
        QCOMPARE(state.complete(*old, true), Completion::Ignored);
        state.reset();
        QCOMPARE(state.complete(*fresh, true), Completion::Ignored);
        QVERIFY(state.observed().postId.isEmpty());
    }

    void semanticNavigationRemapAndReflow()
    {
        using N = TimelineNavigationState;
        using Action = N::Action;
        N state;
        QCOMPARE(state.restore(4, false), Action::None);
        state.begin(QStringLiteral("target"), 4, N::Alignment::Center, 0,
                    N::Anchor{N::AnchorPoint::ItemCenter, -0.25});
        QVERIFY(state.awaiting());
        QCOMPARE(state.finalize(4, false, false), Action::Scroll);
        QCOMPARE(state.restore(7, false), Action::Scroll);
        QCOMPARE(state.index(), 7);
        QCOMPARE(state.restore(7, false), Action::Finalize);
        QCOMPARE(state.finalize(7, true, false), Action::Lock);
        QVERIFY(state.anchor());
        QCOMPARE(state.anchor()->fraction, qreal(-0.25));
        state.locked(7);
        QVERIFY(!state.needsFinalize());
        QCOMPARE(state.restore(7, true), Action::None);
        state.targetReflow();
        QVERIFY(state.needsFinalize());
        QCOMPARE(state.restore(8, true), Action::Remap);
        state.remapped(8);
        QVERIFY(state.needsFinalize());
        QCOMPARE(state.finalize(8, true, true), Action::Lock);
        state.locked(8);
        QCOMPARE(state.restore(8, false), Action::Finalize);
        QVERIFY(state.awaiting());
        state.clear();
        QVERIFY(!state.needsFinalize());
        QVERIFY(!state.anchor());
        QVERIFY(state.postId().isEmpty());
        QCOMPARE(state.finalize(8, true, true), Action::None);
    }

    void deferredUnreadFollowsKnownIdentityAndStructuralShifts()
    {
        TimelineNavigationState state;
        state.beginUnread(5, {});
        state.rowsInserted(0, 3);
        QCOMPARE(state.unreadIndex(), 8);
        state.rowsRemoved(1, 2);
        QCOMPARE(state.unreadIndex(), 6);
        state.reconcileUnread(20, 12, QStringLiteral("known"));
        QCOMPARE(state.unreadIndex(), 12);
        QCOMPARE(state.unreadId(), QStringLiteral("known"));
        state.reconcileUnread(20, 4, QStringLiteral("known"));
        QCOMPARE(state.unreadIndex(), 4);
        state.rowsRemoved(4, 1);
        QCOMPARE(state.unreadIndex(), -1);
        QVERIFY(state.unreadId().isEmpty());
        state.beginUnread(3, QStringLiteral("known"));
        state.reconcileUnread(20, -1, {});
        QCOMPARE(state.unreadIndex(), -1);
        state.beginUnread(19, {});
        state.reconcileUnread(10, 19, {});
        QCOMPARE(state.unreadIndex(), -1);
    }

    void initiallyHiddenMarkReadsOnFirstEntry()
    {
        ManualUnreadVisibilityGate gate;
        gate.markUnread(QStringLiteral("post"), false);

        QVERIFY(gate.update(false));
        QVERIFY(!gate.update(true));
        QVERIFY(!gate.active());
    }
};

QTEST_APPLESS_MAIN(ManualUnreadVisibilityGateTest)
#include "ManualUnreadVisibilityGateTest.moc"
