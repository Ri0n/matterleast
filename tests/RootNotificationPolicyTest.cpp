#include <QtTest>

#include "Settings.h"
#include "notifications/RootNotificationPolicy.h"
#include "plugins/IncomingCallState.h"

using namespace Mattermost;

class RootNotificationPolicyTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultsToMentionsOrFavorites()
    {
        QCOMPARE(CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT,
                 static_cast<int>(ChannelRootNotificationMode::MentionsOrFavorites));
        QCOMPARE(channelRootNotificationModeFromSetting(
                     CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT),
                 ChannelRootNotificationMode::MentionsOrFavorites);
        // Invalid persisted values must never unexpectedly enable notifications
        // for every channel.
        QCOMPARE(channelRootNotificationModeFromSetting(-1),
                 ChannelRootNotificationMode::MentionsOrFavorites);
        QCOMPARE(channelRootNotificationModeFromSetting(999),
                 ChannelRootNotificationMode::MentionsOrFavorites);
    }

    void policyMatrix_data()
    {
        QTest::addColumn<int>("setting");
        QTest::addColumn<bool>("mentioned");
        QTest::addColumn<bool>("favorite");
        QTest::addColumn<bool>("expected");

        // For ordinary public/private channels, mentions always notify.
        // Mode 0 ignores favorites, mode 1 includes them, mode 2 includes all.
        for (int mode = 0; mode <= 2; ++mode) {
            for (int mention = 0; mention <= 1; ++mention) {
                for (int favorite = 0; favorite <= 1; ++favorite) {
                    const bool expected = mention != 0
                        || mode == 2
                        || (mode == 1 && favorite != 0);
                    const QByteArray row = QStringLiteral("mode%1_mention%2_favorite%3")
                        .arg(mode).arg(mention).arg(favorite).toLatin1();
                    QTest::newRow(row.constData())
                        << mode << bool(mention) << bool(favorite) << expected;
                }
            }
        }
    }

    void policyMatrix()
    {
        QFETCH(int, setting);
        QFETCH(bool, mentioned);
        QFETCH(bool, favorite);
        QFETCH(bool, expected);
        QVERIFY(channelRootNotificationModeFromSetting(setting)
                != ChannelRootNotificationMode::MentionsOrFavorites
                || setting == CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT);
        QCOMPARE(shouldNotifyRootPost(
                     false, mentioned, favorite,
                     channelRootNotificationModeFromSetting(setting)),
                 expected);
    }

    void followedThreadNotifications()
    {
        QVERIFY(shouldNotifyThreadReply(true, false));
        QVERIFY(shouldNotifyThreadReply(true, true));
        QVERIFY(shouldNotifyThreadReply(false, true));
        QVERIFY(!shouldNotifyThreadReply(false, false));
    }

    void onlySuppressExactVisibleFocusedDestination()
    {
        QVERIFY(shouldSuppressVisibleNotification(true, true));
        QVERIFY(!shouldSuppressVisibleNotification(true, false));
        QVERIFY(!shouldSuppressVisibleNotification(false, true));
        QVERIFY(!shouldSuppressVisibleNotification(false, false));
    }

    void verifiedCallRequiresCurrentMatchingUnansweredInvitation()
    {
        const QString user = QStringLiteral("recipient");
        const QString post = QStringLiteral("post");
        const QJsonObject active{
            {QStringLiteral("id"), QStringLiteral("call")},
            {QStringLiteral("owner_id"), QStringLiteral("caller")},
            {QStringLiteral("post_id"), post},
            {QStringLiteral("start_at"), double(QDateTime::currentMSecsSinceEpoch())},
            {QStringLiteral("sessions"), QJsonArray{}}
        };
        QVERIFY(verifiedIncomingCallState(active, user, post));
        QVERIFY(!verifiedIncomingCallState(active, user, QStringLiteral("old-post")));
        QVERIFY(!verifiedIncomingCallState(active, QStringLiteral("caller"), post));
        QJsonObject changed = active;
        changed.insert(QStringLiteral("dismissed_notification"), QJsonObject{{user, true}});
        QVERIFY(!verifiedIncomingCallState(changed, user, post));
        changed = active;
        changed.insert(QStringLiteral("sessions"), QJsonArray{
            QJsonObject{{QStringLiteral("user_id"), user}}
        });
        QVERIFY(!verifiedIncomingCallState(changed, user, post));
        changed = active;
        changed.insert(QStringLiteral("start_at"),
            double(QDateTime::currentMSecsSinceEpoch() - 2 * IncomingCallFreshnessMs));
        QVERIFY(!verifiedIncomingCallState(changed, user, post));
        changed.remove(QStringLiteral("sessions"));
        QVERIFY(!verifiedIncomingCallState(changed, user, post));
    }

    void directAndGroupMessagesUnchanged()
    {
        for (int mode = 0; mode <= 2; ++mode) {
            const auto selected = channelRootNotificationModeFromSetting(mode);
            QVERIFY(shouldNotifyRootPost(true, false, false, selected));
            QVERIFY(shouldNotifyRootPost(true, false, true, selected));
        }
    }
};

QTEST_MAIN(RootNotificationPolicyTest)
#include "RootNotificationPolicyTest.moc"
