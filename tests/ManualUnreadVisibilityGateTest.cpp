#include <QtTest>

#include "chat-area/ManualUnreadVisibilityGate.h"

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
