#include <QtTest>

#include "backend/PresenceActivityPolicy.h"
#include "backend/PresenceWebSocketPayload.h"
#include "platform/desktop/activity/WaylandIdleEvidence.h"

using Mattermost::PresenceActivityPolicy;

class PresenceActivityPolicyTest final : public QObject
{
    Q_OBJECT

private slots:
    void automaticWebSocketPresenceNeverOverridesManualStatus()
    {
        const QJsonObject online = Mattermost::automaticPresenceData(true);
        const QJsonObject idle = Mattermost::automaticPresenceData(false);
        QCOMPARE(online.value(QStringLiteral("user_is_active")).toBool(), true);
        QCOMPARE(online.value(QStringLiteral("manual")).toBool(), false);
        QCOMPARE(idle.value(QStringLiteral("user_is_active")).toBool(), false);
        QCOMPARE(idle.value(QStringLiteral("manual")).toBool(), false);
        QCOMPARE(online.size(), 2);
        QCOMPARE(idle.size(), 2);
    }

    void samplingGapRequiresMissingTimerTicks()
    {
        QVERIFY(!PresenceActivityPolicy::missedSamples(0, 90000));
        QVERIFY(!PresenceActivityPolicy::missedSamples(90000, 91000));
        QVERIFY(!PresenceActivityPolicy::missedSamples(90000, 30000));
        QVERIFY(PresenceActivityPolicy::missedSamples(90000, 150000));
        QVERIFY(!PresenceActivityPolicy::missedSamples(150000, 151000));
    }

    void sendsOncePerMinuteWhileActive()
    {
        PresenceActivityPolicy policy;
        QVERIFY(policy.shouldSendActive(1000, 200, true));
        QVERIFY(!policy.shouldSendActive(2000, 0, true));
        QVERIFY(!policy.shouldSendActive(60999, 0, true));
        QVERIFY(policy.shouldSendActive(61000, 0, true));
        QVERIFY(!policy.shouldSendActive(61001, 0, true));
    }

    void idleThresholdAndResume()
    {
        PresenceActivityPolicy policy;
        QVERIFY(policy.shouldSendActive(1000, 0, true));
        QVERIFY(!policy.shouldSendActive(2000, 60000, true));
        // Just over 60s idle; the server decides when status becomes Away.
        QVERIFY(!policy.shouldSendActive(3000, 60001, true));
        QVERIFY(policy.shouldSendActive(4000, 100, true));
        QVERIFY(!policy.shouldSendActive(4001, 0, true));
    }

    void disconnectionAndReconnect()
    {
        PresenceActivityPolicy policy;
        QVERIFY(policy.shouldSendActive(1000, 0, true));
        QVERIFY(!policy.shouldSendActive(2000, 0, false));
        QVERIFY(policy.shouldSendActive(3000, 0, true));
    }

    void unknownIdleDoesNotClaimUserIsOnline()
    {
        PresenceActivityPolicy policy;
        QVERIFY(!policy.shouldSendActive(1000, -1, true));
        QVERIFY(policy.shouldSendActive(2000, 0, true));
        QVERIFY(!policy.shouldSendActive(3000, -1, true));
        QVERIFY(policy.shouldSendActive(4000, 0, true));
    }

    void compositorWatchRequiresFreshEvidence()
    {
        Mattermost::WaylandIdleEvidence watch;
        QCOMPARE(watch.idleMs(0), qint64(-1));
        watch.arm(1000);
        QCOMPARE(watch.idleMs(4000), qint64(-1)); // no compositor acknowledgement
        watch.confirm(1000);
        QCOMPARE(watch.idleMs(1999), qint64(-1));
        // Initial idle may predate app startup by hours.
        watch.idled(2000);
        QCOMPARE(watch.idleMs(4000), qint64(-1));
        watch.resumed();
        QCOMPARE(watch.idleMs(4000), qint64(0));
        watch.idled(5000);
        QCOMPARE(watch.idleMs(5000), qint64(1000));
        QCOMPARE(watch.idleMs(64001), qint64(60001));
        watch.resumed();
        QCOMPARE(watch.idleMs(65000), qint64(0));
        watch.arm(66000);
        QCOMPARE(watch.idleMs(67000), qint64(-1));
    }

    void compositorActivityDoesNotRequireApplicationInput()
    {
        Mattermost::WaylandIdleEvidence watch;
        PresenceActivityPolicy policy;
        watch.arm(1000);
        watch.confirm(1000);
        // No idle event over the observation interval means the seat is
        // active, even though MatterLeast has not received Qt input.
        QVERIFY(policy.shouldSendActive(3000, watch.idleMs(3000), true));
        QVERIFY(policy.shouldSendActive(63000, watch.idleMs(63000), true));
        watch.idled(64000);
        QVERIFY(!policy.shouldSendActive(123001, watch.idleMs(123001), true));
        watch.resumed();
        QVERIFY(policy.shouldSendActive(124000, watch.idleMs(124000), true));
    }

    void monotonicClockDiscontinuityRecovers()
    {
        PresenceActivityPolicy policy;
        QVERIFY(policy.shouldSendActive(10000, 0, true));
        QVERIFY(policy.shouldSendActive(100, 0, true));
    }
};

QTEST_GUILESS_MAIN(PresenceActivityPolicyTest)
#include "PresenceActivityPolicyTest.moc"
