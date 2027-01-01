#include <QtTest>

#include "backend/TypingActivityState.h"

using namespace Mattermost;

class TypingActivityStateTest : public QObject
{
    Q_OBJECT

private slots:
    void usersAreSortedAndExpireIndependently()
    {
        TypingActivityState state;
        const QString a = QStringLiteral("user-a");
        const QString b = QStringLiteral("user-b");

        QVERIFY(!state.observe({}, 0, 7000));
        QVERIFY(state.observe(b, 100, 7000));
        QVERIFY(!state.observe(b, 500, 7000));
        QVERIFY(state.observe(a, 800, 7000));
        QCOMPARE(state.users(), (QStringList {a, b}));
        QCOMPARE(state.nextExpiryMs(), qint64(7500));
        QVERIFY(!state.expire(7100));
        QVERIFY(state.contains(b));
        QVERIFY(state.expire(7500));
        QVERIFY(!state.contains(b));
        QCOMPARE(state.users(), QStringList {a});
        QCOMPARE(state.nextExpiryMs(), qint64(7800));
    }

    void postingOnlyRemovesMatchingUser()
    {
        TypingActivityState state;
        const QString a = QStringLiteral("user-a");
        const QString b = QStringLiteral("user-b");
        QVERIFY(state.observe(a, 0, 7000));
        QVERIFY(state.observe(b, 0, 7000));
        QVERIFY(!state.remove(QStringLiteral("missing")));
        QVERIFY(state.remove(a));
        QVERIFY(!state.remove(a));
        QCOMPARE(state.users(), QStringList {b});
    }

    void expiredEventDoesNotRemoveRefreshedUser()
    {
        TypingActivityState state;
        const QString user = QStringLiteral("user-a");
        QVERIFY(state.observe(user, 100, 7000));
        QVERIFY(!state.observe(user, 6000, 7000));
        QVERIFY(!state.expire(7100));
        QCOMPARE(state.nextExpiryMs(), qint64(13000));
        QVERIFY(state.expire(13000));
        QVERIFY(!state.expire(13000));
        QVERIFY(state.users().isEmpty());
    }

    void simultaneousExpiryAndClearReportOnlyChanges()
    {
        TypingActivityState state;
        QVERIFY(state.observe(QStringLiteral("user-a"), 100, 1));
        QVERIFY(state.observe(QStringLiteral("user-b"), 100, 1000));
        QCOMPARE(state.nextExpiryMs(), qint64(1100));
        QVERIFY(state.expire(1100));
        QVERIFY(!state.clear());
        QVERIFY(state.observe(QStringLiteral("user-c"), 1200, 7000));
        QVERIFY(state.clear());
        QVERIFY(!state.clear());
        QVERIFY(state.users().isEmpty());
        QCOMPARE(state.nextExpiryMs(), std::numeric_limits<qint64>::max());
    }
};

QTEST_GUILESS_MAIN(TypingActivityStateTest)
#include "TypingActivityStateTest.moc"
