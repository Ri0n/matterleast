#include <QtTest>

#include "Settings.h"
#include "notifications/RootNotificationPolicy.h"
#include "notifications/SoundTheme.h"
#include <QVariantMap>
#include "plugins/IncomingCallState.h"

using namespace Mattermost;

class RootNotificationPolicyTest : public QObject
{
    Q_OBJECT

private slots:
    void soundEventPrecedenceAndServerEvidence()
    {
        QCOMPARE(postSoundEvent(true, true, true, true), SoundEvent::KTalk);
        QCOMPARE(postSoundEvent(false, true, true, true), SoundEvent::PersonalMention);
        QCOMPARE(postSoundEvent(false, true, false, true), SoundEvent::Mention);
        QCOMPARE(postSoundEvent(false, false, true, true), SoundEvent::Favorite);
        QCOMPARE(postSoundEvent(false, false, false, false), SoundEvent::Message);
    }

    void soundOverridesAndInheritance()
    {
        QVariantMap values;
        const auto read = [&](const QString& key, const QVariant& fallback) {
            return values.value(key, fallback);
        };
        const auto mention = resolveSound(SoundEvent::Mention, read);
        QCOMPARE(mention.source, QStringLiteral("builtin:mention"));
        QCOMPARE(resolveSound(SoundEvent::PersonalMention, read).source, mention.source);
        values.insert(soundModeKey(SoundEvent::Mention), QStringLiteral("off"));
        QCOMPARE(resolveSound(SoundEvent::PersonalMention, read).kind, SoundChoice::Silent);
        values.insert(soundModeKey(SoundEvent::PersonalMention), QStringLiteral("theme"));
        QCOMPARE(resolveSound(SoundEvent::PersonalMention, read).source, QStringLiteral("builtin:personalMention"));
        values.insert(soundModeKey(SoundEvent::PersonalMention), QStringLiteral("custom"));
        QCOMPARE(resolveSound(SoundEvent::PersonalMention, read).kind, SoundChoice::Silent);
        values.insert(soundFileKey(SoundEvent::PersonalMention), QStringLiteral("/synthetic/tone.wav"));
        QCOMPARE(resolveSound(SoundEvent::PersonalMention, read).source, QStringLiteral("/synthetic/tone.wav"));
        QCOMPARE(resolveSound(SoundEvent::Sent, read).kind, SoundChoice::Silent);
        QCOMPARE(resolveSound(SoundEvent::Missed, read).kind, SoundChoice::Silent);
        QCOMPARE(resolveSound(SoundEvent::Declined, read).source, QStringLiteral("builtin:declined"));
        values.insert(soundModeKey(SoundEvent::Sent), QStringLiteral("theme"));
        QCOMPARE(resolveSound(SoundEvent::Sent, read).source, QStringLiteral("builtin:sent"));
        values.insert(soundModeKey(SoundEvent::Missed), QStringLiteral("theme"));
        QCOMPARE(resolveSound(SoundEvent::Missed, read).source, QStringLiteral("builtin:missed"));
        QCOMPARE(resolveSound(SoundEvent::IncomingCall, read).source, QStringLiteral("builtin:incomingCall"));
        values.insert(QStringLiteral("sounds/theme"), QStringLiteral("minimal"));
        QCOMPARE(resolveSound(SoundEvent::Favorite, read).source, QStringLiteral("builtin:minimal:favorite"));
        values.insert(QStringLiteral("sounds/theme"), QStringLiteral("system"));
        QCOMPARE(resolveSound(SoundEvent::Message, read).kind, SoundChoice::System);
        QCOMPARE(resolveSound(SoundEvent::IncomingCall, read).source, QStringLiteral(":/sounds/incoming-call.wav"));
        QCOMPARE(resolveSound(SoundEvent::Declined, read).source, QStringLiteral("builtin:declined"));
        QCOMPARE(resolveSound(SoundEvent::Declined, read, false).kind, SoundChoice::Silent);
        values.insert(QStringLiteral("sounds/theme"), QStringLiteral("silent"));
        QCOMPARE(resolveSound(SoundEvent::Sent, read).kind, SoundChoice::Silent);
        QCOMPARE(resolveSound(SoundEvent::KTalk, read, false).kind, SoundChoice::Silent);
        values.insert(QStringLiteral("sounds/volume"), 0);
        QCOMPARE(resolveSound(SoundEvent::PersonalMention, read).kind, SoundChoice::Silent);
    }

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
        QVariantMap values{{CHANNEL_ROOT_NOTIFICATION_MODE, setting}};
        const auto defaults = legacyNotificationDelivery([&](const QString& key, const QVariant& fallback) {
            return values.value(key, fallback);
        });
        QCOMPARE(rootPostDelivery(false, mentioned, favorite, defaults) != NotificationDelivery::Off,
                 expected);
    }

    void deliveryPrecedenceAndLegacyOptions()
    {
        using D = NotificationDelivery;
        QVariantMap values;
        const auto read = [&](const QString& key, const QVariant& fallback) {
            return values.value(key, fallback);
        };
        auto settings = messageNotificationDelivery(read);
        QCOMPARE(settings.direct, D::PopupAndSound);
        QCOMPARE(settings.channelMentions, D::PopupAndSound);
        QCOMPARE(settings.threadMentions, D::PopupAndSound);
        QCOMPARE(settings.favorites, D::PopupAndSound);
        QCOMPARE(settings.allChannels, D::Off);
        QCOMPARE(settings.followed, D::PopupOnly);
        QCOMPARE(settings.threadTabs, D::PopupAndSound);
        QCOMPARE(threadReplyDelivery(true, false, false, settings), D::PopupAndSound);
        QCOMPARE(threadReplyDelivery(false, false, true, settings), D::PopupOnly);
        QCOMPARE(threadReplyDelivery(false, true, false, settings), D::PopupAndSound);
        QCOMPARE(threadReplyDelivery(false, true, true, settings), D::PopupAndSound);
        QCOMPARE(legacyNotificationDelivery(read).followed, D::PopupAndSound);

        values.insert(NOTIFY_FOLLOWED_THREADS, false);
        values.insert(NOTIFY_CHANNEL_MENTIONS, false);
        values.insert(NOTIFY_CHANNEL_FAVORITES, true);
        settings = messageNotificationDelivery(read);
        QCOMPARE(threadReplyDelivery(false, false, true, settings), D::Off);
        QCOMPARE(threadReplyDelivery(false, true, false, settings), D::PopupAndSound);
        QCOMPARE(threadReplyDelivery(true, false, false, settings), D::PopupAndSound);
        QCOMPARE(rootPostDelivery(false, true, false, settings), D::Off);
        QCOMPARE(rootPostDelivery(false, false, true, settings), D::PopupAndSound);

        values.insert(NOTIFY_DELIVERY_FOLLOWED, int(D::PopupOnly));
        values.insert(NOTIFY_DELIVERY_THREAD_TABS, int(D::PopupAndSound));
        values.insert(NOTIFY_DELIVERY_THREAD_MENTIONS, int(D::PopupOnly));
        values.insert(NOTIFY_DELIVERY_ALL, int(D::PopupAndSound));
        values.insert(NOTIFY_DELIVERY_FAVORITES, int(D::PopupOnly));
        values.insert(NOTIFY_DELIVERY_CHANNEL_MENTIONS, int(D::PopupAndSound));
        settings = messageNotificationDelivery(read);
        QCOMPARE(threadReplyDelivery(false, false, true, settings), D::PopupOnly);
        QCOMPARE(threadReplyDelivery(false, true, true, settings), D::PopupAndSound);
        QCOMPARE(threadReplyDelivery(false, true, false, settings), D::PopupAndSound);
        QCOMPARE(threadReplyDelivery(true, true, true, settings), D::PopupOnly);
        QCOMPARE(threadReplyDelivery(false, false, false, settings), D::Off);
        QCOMPARE(rootPostDelivery(false, false, true, settings), D::PopupOnly);
        QCOMPARE(rootPostDelivery(false, true, true, settings), D::PopupAndSound);
        QCOMPARE(rootPostDelivery(false, false, false, settings), D::PopupAndSound);
        // A silent notification must remain silent even with an audible theme.
        QCOMPARE(resolveSound(SoundEvent::Message, read,
            threadReplyDelivery(false, false, true, settings) == D::PopupAndSound).kind, SoundChoice::Silent);

        values.insert(NOTIFY_DELIVERY_THREAD_TABS, int(D::Off));
        values.insert(NOTIFY_DELIVERY_THREAD_MENTIONS, int(D::Off));
        settings = messageNotificationDelivery(read);
        QCOMPARE(threadReplyDelivery(false, true, true, settings), D::PopupOnly);
        QCOMPARE(threadReplyDelivery(true, false, false, settings), D::Off);

        values.insert(NOTIFY_DELIVERY_FOLLOWED, 99);
        QCOMPARE(messageNotificationDelivery(read).followed, D::Off);
        values.insert(NOTIFY_DELIVERY_FAVORITES, QStringLiteral("invalid"));
        QCOMPARE(messageNotificationDelivery(read).favorites, D::PopupAndSound);
        // The desktop keys never change the legacy policy used by Android.
        QCOMPARE(legacyNotificationDelivery(read).favorites, D::PopupAndSound);
        QCOMPARE(legacyNotificationDelivery(read).threadTabs, D::Off);
        QCOMPARE(legacyNotificationDelivery(read).threadMentions, D::PopupAndSound);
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
            QVariantMap values{{CHANNEL_ROOT_NOTIFICATION_MODE, mode}};
            const auto read = [&](const QString& key, const QVariant& fallback) {
                return values.value(key, fallback);
            };
            const auto defaults = messageNotificationDelivery(read);
            QCOMPARE(rootPostDelivery(true, false, false, defaults), NotificationDelivery::PopupAndSound);
            QCOMPARE(rootPostDelivery(true, false, true, defaults), NotificationDelivery::PopupAndSound);
            values.insert(NOTIFY_DELIVERY_DIRECT, int(NotificationDelivery::Off));
            QCOMPARE(rootPostDelivery(true, true, true, messageNotificationDelivery(read)), NotificationDelivery::Off);
        }
    }
};

QTEST_MAIN(RootNotificationPolicyTest)
#include "RootNotificationPolicyTest.moc"
