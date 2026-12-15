#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>
#include <QApplication>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QPixmap>
#include <functional>

#include "plugins/PluginHost.h"
#include "plugins/api/CallsHostInterface.h"
#include "plugins/api/CallsProviderInterface.h"
#include "plugins/api/ConversationAccessingHost.h"
#include "plugins/api/ConversationMenuInterface.h"

namespace {

class EmptyConversationHost final
    : public MatterLeast::PluginApi::ConversationAccessingHost
{
public:
    QString displayName(const QString&) const override { return {}; }
    QString reference(const QString&) const override { return {}; }
    void open(const QString&, const QString&) override {}
    void openInNewTab(const QString&, const QString&) override {}
};

class FakeCallsHost final : public MatterLeast::PluginApi::CallsHostInterface
{
public:
    bool authenticated(const QString& accountId) const override
    { return signedIn && accountId == QLatin1String("account-A"); }
    QString localUserId(const QString&) const override
    { return QStringLiteral("user-A"); }
    QString selectedAccountId() const override
    { return QStringLiteral("account-A"); }
    QString connectionId(const QString&) const override
    { return localConnection; }
    QString conversationDisplayName(const QString&, const QString& channelId) const override
    { return channelId; }
    QString userDisplayName(const QString&, const QString& userId) const override
    { return QStringLiteral("name:") + userId; }

    void request(const QString& accountId, const QString& method, const QString& path,
                 const QJsonObject&, QObject* context, Reply callback) override
    {
        lastAccountId = accountId;
        requestImpl(method, path, context, std::move(callback));
    }

    void requestImpl(const QString& method, const QString& path,
                     QObject* context, Reply callback)
    {
        lastRequestMethod = method;
        lastRequestPath = path;
        if (method == QLatin1String("GET") && path.startsWith(QLatin1String("api/v4/posts/"))) {
            ++terminalRequests;
            QTimer::singleShot(0, context, [this, callback] { callback(200, terminalPost); });
            return;
        }
        if (method == QLatin1String("GET")
            && path == QLatin1String("plugins/com.mattermost.calls/channel-A")) {
            ++retryRequests;
            QTimer::singleShot(0, context, [this, callback] { callback(200, retryResponse); });
            return;
        }
        ++configRequests;
        const bool valid = method == QLatin1String("GET")
            && path == QLatin1String("plugins/com.mattermost.calls/config");
        QTimer::singleShot(0, context, [this, callback, valid] {
            ++configReplies;
            callback(valid ? configStatus : 404,
                     {{QStringLiteral("ICEServersConfigs"), QJsonArray()},
                      {QStringLiteral("EnableVideo"), enableVideo}});
        });
    }

    bool sendAction(const QString& accountId, const QString& action,
                    const QJsonObject& body) override
    {
        lastAccountId = accountId;
        actions.append(action);
        lastActionData = body;
        return !forwardAction || forwardAction(action, body);
    }

    bool sendSdp(const QString& accountId, const QJsonObject& description) override
    {
        lastAccountId = accountId;
        if (description.value(QStringLiteral("type")) == QLatin1String("offer")
            && !description.value(QStringLiteral("sdp")).toString().isEmpty()) {
            offers.append(description);
        }
        return !forwardSdp || forwardSdp(description);
    }

    void providerChanged() override { ++changed; }

    QString localConnection = QStringLiteral("conn-A");
    std::function<bool(const QString&, const QJsonObject&)> forwardAction;
    std::function<bool(const QJsonObject&)> forwardSdp;
    bool signedIn = true;
    bool enableVideo = true;
    int configStatus = 200;
    int retryRequests = 0;
    QJsonObject retryResponse;
    int terminalRequests = 0;
    QJsonObject terminalPost;
    int configRequests = 0;
    int configReplies = 0;
    int changed = 0;
    QString lastAccountId;
    QString lastRequestMethod;
    QString lastRequestPath;
    QStringList actions;
    QJsonObject lastActionData;
    QList<QJsonObject> offers;
};

} // namespace

class CallsGStreamerTest final : public QObject
{
    Q_OBJECT
private slots:
    void loadsAndCreatesRealLocalOpusOffer()
    {
        const QString path = qEnvironmentVariable("MATTERLEAST_CALLS_PLUGIN_PATH");
        QVERIFY2(!path.isEmpty(), "Missing Calls GStreamer test plugin");
        EmptyConversationHost conversations;
        FakeCallsHost calls;
        Mattermost::PluginHost loader(path, conversations, &calls);
        QVERIFY(loader.hasValidMetadata());
        QVERIFY(loader.loadAndEnable());

        auto* provider = qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(
            loader.instance());
        QVERIFY(provider);
        struct ScopedPluginCleanup {
            MatterLeast::PluginApi::CallsProviderInterface* provider;
            Mattermost::PluginHost* loader;
            ~ScopedPluginCleanup()
            {
                if (!loader->instance()) {
                    return;
                }
                if (provider->snapshot().state
                    != MatterLeast::PluginApi::CallsState::Idle) {
                    provider->leaveCall();
                }
                loader->disableAndUnload();
            }
        } cleanup{provider, &loader};
        QSignalSpy declinedSignal(loader.instance(), SIGNAL(outgoingCallDeclined(QString,QString,QString,QString)));
        QVERIFY(declinedSignal.isValid());
        auto* menu = qobject_cast<MatterLeast::PluginApi::ConversationMenuInterface*>(
            loader.instance());
        QVERIFY(menu);
        QCOMPARE(menu->conversationMenuActions(QStringLiteral("channel-A"), {}).size(), 1);

        QVERIFY(provider->joinCall(QStringLiteral("account-A"), QStringLiteral("channel-A")));
        QWidget* window = nullptr;
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == QLatin1String("callsWindow")) {
                window = widget;
                break;
            }
        }
        QVERIFY(window);
        QCOMPARE(window->windowTitle(), QStringLiteral("Call — channel-A"));
        auto* end = window->findChild<QPushButton*>(QStringLiteral("callsEnd"));
        QVERIFY(end);
        QCOMPARE(end->text(), QStringLiteral("Cancel"));
        QCOMPARE(calls.configRequests, 1);
        QCOMPARE(calls.lastRequestMethod, QStringLiteral("GET"));
        QCOMPARE(calls.lastAccountId, QStringLiteral("account-A"));
        QCOMPARE(calls.lastRequestPath,
                 QStringLiteral("plugins/com.mattermost.calls/config"));
        QTRY_COMPARE_WITH_TIMEOUT(calls.configReplies, 1, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(calls.actions.contains(
            QStringLiteral("custom_com.mattermost.calls_join")), 3000);
        QCOMPARE(calls.lastActionData.value(QStringLiteral("channelID")).toString(),
                 QStringLiteral("channel-A"));

        // No RTC session may be constructed before server join acknowledgement.
        QCOMPARE(provider->snapshot().state,
                 MatterLeast::PluginApi::CallsState::Connecting);
        QVERIFY(calls.offers.isEmpty());
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_join"),
            {{QStringLiteral("connID"), QStringLiteral("conn-A")}}, {});
        QTRY_VERIFY_WITH_TIMEOUT(!calls.offers.isEmpty(), 18000);

        const QString sdp = calls.offers.first()
                            .value(QStringLiteral("sdp")).toString();
        QVERIFY(sdp.contains(QStringLiteral("m=audio")));
        QVERIFY(sdp.contains(QStringLiteral("m=video")));
        QVERIFY(sdp.contains(QStringLiteral("m=application")));
        const QString videoSection = sdp.section(
            QStringLiteral("m=video"), 1).section(QStringLiteral("m=application"), 0, 0);
        QVERIFY2(videoSection.contains(QStringLiteral(" msid:"))
                     || videoSection.contains(QStringLiteral("a=msid:")),
                 qPrintable(videoSection));
        QVERIFY(sdp.contains(QStringLiteral("opus/48000/2")));

        // Official Calls sends a full state snapshot after join. A late
        // participant did not receive the existing peers' earlier joins.
        // A creator's call_start supplies the post identity even if a
        // subsequent state snapshot does not contain post_id.
        provider->onServerEvent(QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_call_start"),
            {{QStringLiteral("id"), QStringLiteral("call-abc")},
             {QStringLiteral("post_id"), QStringLiteral("test-call-post")},
             {QStringLiteral("owner_id"), QStringLiteral("user-A")},
             {QStringLiteral("channelID"), QStringLiteral("channel-A")}}, {});
        provider->onServerEvent(QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_joined"),
            {{QStringLiteral("user_id"), QStringLiteral("user-A")},
             {QStringLiteral("session_id"), QStringLiteral("conn-A")}},
            {{QStringLiteral("channel_id"), QStringLiteral("channel-A")}});
        const QJsonObject callState {
            {QStringLiteral("id"), QStringLiteral("call-abc")},
            {QStringLiteral("sessions"), QJsonArray {
                QJsonObject {
                    {QStringLiteral("session_id"), QStringLiteral("session-alice")},
                    {QStringLiteral("user_id"), QStringLiteral("alice")},
                    {QStringLiteral("unmuted"), true}
                },
                QJsonObject {
                    {QStringLiteral("session_id"), QStringLiteral("session-bob")},
                    {QStringLiteral("user_id"), QStringLiteral("bob")},
                    {QStringLiteral("unmuted"), false}
                }
            }}
        };
        const QJsonObject stateEvent {
            {QStringLiteral("channel_id"), QStringLiteral("channel-A")},
            {QStringLiteral("call"),
             QString::fromUtf8(QJsonDocument(callState).toJson(QJsonDocument::Compact))}
        };
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_call_state"),
            stateEvent, {});
        QCOMPARE(provider->snapshot().callId, QStringLiteral("call-abc"));
        QCOMPARE(provider->snapshot().accountId, QStringLiteral("account-A"));
        QCOMPARE(provider->snapshot().participants.size(), 2);
        QCOMPARE(window->findChildren<QFrame*>(QStringLiteral("callsParticipantTile")).size(), 2);
        QCOMPARE(provider->snapshot().participants.at(0).userId, QStringLiteral("alice"));
        QCOMPARE(provider->snapshot().participants.at(1).userId, QStringLiteral("bob"));
        QCOMPARE(provider->snapshot().participants.at(1).displayName,
                 QStringLiteral("name:bob"));
        QVERIFY(provider->snapshot().participants.at(1).microphoneMuted);
        auto* bobTile = [&]() -> QFrame* {
            for (QFrame* tile : window->findChildren<QFrame*>(
                     QStringLiteral("callsParticipantTile"))) {
                if (tile->property("sessionId").toString()
                    == QStringLiteral("session-bob")) return tile;
            }
            return nullptr;
        }();
        QVERIFY(bobTile);
        auto* bobMuteLabel = bobTile->findChild<QLabel*>(
            QStringLiteral("callsParticipantMute"));
        QVERIFY(bobMuteLabel);
        QCOMPARE(bobMuteLabel->text(), QStringLiteral("Microphone off"));

        // Even identical channel/session IDs on another server must be ignored.
        provider->onServerEvent(QStringLiteral("account-B"),
            QStringLiteral("custom_com.mattermost.calls_user_unmuted"),
            {{QStringLiteral("userID"), QStringLiteral("bob")},
             {QStringLiteral("session_id"), QStringLiteral("session-bob")}},
            {{QStringLiteral("channel_id"), QStringLiteral("channel-A")}});
        QVERIFY(provider->snapshot().participants.at(1).microphoneMuted);

        // The official server emits userID (camelCase) for mute changes,
        // while join events and call_state use user_id.
        const QJsonObject bobIdentity {
            {QStringLiteral("userID"), QStringLiteral("bob")},
            {QStringLiteral("session_id"), QStringLiteral("session-bob")}
        };
        const QJsonObject inChannel {
            {QStringLiteral("channel_id"), QStringLiteral("channel-A")}
        };
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_unmuted"),
            bobIdentity, inChannel);
        QVERIFY(!provider->snapshot().participants.at(1).microphoneMuted);
        QCOMPARE(bobMuteLabel->text(), QStringLiteral("Microphone on"));

        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_muted"),
            bobIdentity, {{QStringLiteral("channel_id"),
                          QStringLiteral("unrelated-channel")}});
        QVERIFY(!provider->snapshot().participants.at(1).microphoneMuted);
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_muted"),
            {{QStringLiteral("userID"), QStringLiteral("someone-else")},
             {QStringLiteral("session_id"), QStringLiteral("session-bob")}},
            inChannel);
        QVERIFY(!provider->snapshot().participants.at(1).microphoneMuted);
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_muted"),
            bobIdentity, inChannel);
        QVERIFY(provider->snapshot().participants.at(1).microphoneMuted);
        QCOMPARE(bobMuteLabel->text(), QStringLiteral("Microphone off"));

        auto* activity = bobTile->findChild<QLabel*>(
            QStringLiteral("callsParticipantActivity"));
        QVERIFY(activity);
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_voice_on"),
            bobIdentity, inChannel);
        QCOMPARE(activity->text(), QStringLiteral("Speaking"));
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_raise_hand"),
            bobIdentity, inChannel);
        QVERIFY(activity->text().contains(QStringLiteral("Hand raised")));
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_screen_on"),
            bobIdentity, inChannel);
        QVERIFY(activity->text().contains(QStringLiteral("Sharing screen")));
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_voice_off"),
            bobIdentity, inChannel);
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_unraise_hand"),
            bobIdentity, inChannel);
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_screen_off"),
            bobIdentity, inChannel);
        QVERIFY(activity->text().isEmpty());

        // A call_state from another channel must not overwrite our state.
        QJsonObject foreignState = stateEvent;
        foreignState.insert(QStringLiteral("channel_id"),
                            QStringLiteral("unrelated-channel"));
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_call_state"),
            foreignState, {});
        QCOMPARE(provider->snapshot().participants.size(), 2);

        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_joined"),
            {{QStringLiteral("user_id"), QStringLiteral("charlie")},
             {QStringLiteral("session_id"), QStringLiteral("session-charlie")}},
            {{QStringLiteral("channel_id"), QStringLiteral("channel-A")}});
        QCOMPARE(provider->snapshot().participants.size(), 3);
        QCOMPARE(window->findChildren<QFrame*>(QStringLiteral("callsParticipantTile")).size(), 3);
        QVERIFY(provider->snapshot().participants.at(2).microphoneMuted);
        provider->onServerEvent(
            QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_user_left"),
            {{QStringLiteral("user_id"), QStringLiteral("charlie")},
             {QStringLiteral("session_id"), QStringLiteral("session-charlie")}},
            {{QStringLiteral("channel_id"), QStringLiteral("channel-A")}});
        QCOMPARE(provider->snapshot().participants.size(), 2);
        QCOMPARE(window->findChildren<QFrame*>(QStringLiteral("callsParticipantTile")).size(), 2);

        // Native plugin must refuse to unload with a live media pipeline.
        QVERIFY(!loader.disableAndUnload());
        // The server's terminal post is exact-account/channel/post evidence,
        // and does not need a participant session_id.
        const auto terminalEvent = [](const QString& postId, const QString& status) {
            const QJsonObject post {
                {QStringLiteral("id"), postId},
                {QStringLiteral("type"), QStringLiteral("custom_calls")},
                {QStringLiteral("props"), QJsonObject {
                    {QStringLiteral("end_at"), 1000},
                    {QStringLiteral("call_status"), status}
                }}
            };
            return QJsonObject{{QStringLiteral("post"), QString::fromUtf8(
                QJsonDocument(post).toJson(QJsonDocument::Compact))}};
        };
        const QJsonObject broadcast{{QStringLiteral("channel_id"), QStringLiteral("channel-A")}};
        provider->onServerEvent(QStringLiteral("account-B"), QStringLiteral("post_edited"),
            terminalEvent(QStringLiteral("test-call-post"), QStringLiteral("declined")), broadcast);
        provider->onServerEvent(QStringLiteral("account-A"), QStringLiteral("post_edited"),
            terminalEvent(QStringLiteral("other-call-post"), QStringLiteral("declined")), broadcast);
        QVERIFY(provider->snapshot().state != MatterLeast::PluginApi::CallsState::Failed);
        // Lose both terminal WebSocket events. A media error must recover
        // the exact server post instead of leaving an erroneous failure.
        calls.terminalPost = QJsonDocument::fromJson(terminalEvent(
            QStringLiteral("test-call-post"), QStringLiteral("declined"))
            .value(QStringLiteral("post")).toString().toUtf8()).object();
        calls.terminalPost.insert(QStringLiteral("channel_id"), QStringLiteral("channel-A"));
        provider->onServerEvent(QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_error"),
            {{QStringLiteral("connID"), QStringLiteral("conn-A")},
             {QStringLiteral("data"), QStringLiteral("Synthetic transport failure")}}, {});
        QTRY_COMPARE(provider->snapshot().errorMessage, QStringLiteral("Call declined"));
        QCOMPARE(calls.terminalRequests, 1);
        QCOMPARE(declinedSignal.count(), 1);
        QCOMPARE(declinedSignal.at(0).at(2).toString(), QStringLiteral("call-abc"));
        provider->onServerEvent(QStringLiteral("account-A"), QStringLiteral("post_edited"),
            terminalEvent(QStringLiteral("test-call-post"), QStringLiteral("declined")), broadcast);
        QCOMPARE(declinedSignal.count(), 1);
        QCOMPARE(provider->snapshot().state, MatterLeast::PluginApi::CallsState::Failed);
        QCOMPARE(provider->snapshot().errorMessage, QStringLiteral("Call declined"));
        QVERIFY(provider->snapshot().participants.isEmpty());
        const auto leaves = calls.actions.count(QStringLiteral("custom_com.mattermost.calls_leave"));
        QCOMPARE(leaves, 1);
        provider->onConnectionChanged(QStringLiteral("account-A"), false);
        QCOMPARE(provider->snapshot().errorMessage, QStringLiteral("Call declined"));
        provider->onServerEvent(QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_call_end"), {}, broadcast);
        QCOMPARE(provider->snapshot().errorMessage, QStringLiteral("Call declined"));
        auto* retry = window->findChild<QPushButton*>(QStringLiteral("callsRetry"));
        auto* subtitle = window->findChild<QLabel*>(QStringLiteral("callsHeaderSubtitle"));
        QVERIFY(retry && retry->isVisible() && retry->isEnabled());
        QVERIFY(subtitle && !subtitle->isVisible());
        // Do not join another call that was started while showing the result.
        calls.retryResponse = {{QStringLiteral("call"), QJsonObject{
            {QStringLiteral("id"), QStringLiteral("another-call")}}}};
        retry->click();
        QTRY_COMPARE(provider->snapshot().errorMessage, QStringLiteral("Another call is already active"));
        QCOMPARE(calls.retryRequests, 1);
        QVERIFY(retry->isEnabled());
        calls.retryResponse = {};
        const int joins = calls.actions.count(QStringLiteral("custom_com.mattermost.calls_join"));
        retry->click();
        QTRY_COMPARE(calls.retryRequests, 2);
        // A rapid retry must not reuse the previous RTC connection ID
        // inside the upstream delayed-close grace period.
        QCOMPARE(calls.actions.count(QStringLiteral("custom_com.mattermost.calls_join")), joins);
        QTRY_COMPARE_WITH_TIMEOUT(calls.actions.count(
            QStringLiteral("custom_com.mattermost.calls_join")), joins + 1, 10000);
        QCOMPARE(provider->snapshot().accountId, QStringLiteral("account-A"));
        QCOMPARE(provider->snapshot().channelId, QStringLiteral("channel-A"));
        QVERIFY(!retry->isVisible());
        QCOMPARE(calls.actions.count(QStringLiteral("custom_com.mattermost.calls_leave")), leaves);
        // Finish this call without closing its result window, then join a
        // new call. A stale result or retry must not block admission.
        provider->onServerEvent(QStringLiteral("account-A"),
            QStringLiteral("custom_com.mattermost.calls_call_start"),
            {{QStringLiteral("id"), QStringLiteral("second-call")},
             {QStringLiteral("post_id"), QStringLiteral("second-call-post")},
             {QStringLiteral("owner_id"), QStringLiteral("user-A")},
             {QStringLiteral("channelID"), QStringLiteral("channel-A")}}, {});
        provider->onServerEvent(QStringLiteral("account-A"), QStringLiteral("post_edited"),
            terminalEvent(QStringLiteral("second-call-post"), QStringLiteral("ended")), broadcast);
        QCOMPARE(provider->snapshot().state, MatterLeast::PluginApi::CallsState::Failed);
        QVERIFY(window->isVisible());
        QVERIFY(provider->joinCall(QStringLiteral("account-A"), QStringLiteral("channel-A")));
        QCOMPARE(provider->snapshot().state, MatterLeast::PluginApi::CallsState::Connecting);
        QVERIFY(!retry->isVisible());
        QVERIFY(!provider->joinCall(QStringLiteral("account-A"), QStringLiteral("channel-A")));
        const int beforeCancel = calls.actions.count(QStringLiteral("custom_com.mattermost.calls_leave"));
        QVERIFY(provider->leaveCall());
        // Cancel during retirement: no leave may target an unsent join.
        QCOMPARE(calls.actions.count(QStringLiteral("custom_com.mattermost.calls_leave")), beforeCancel);
        QCOMPARE(provider->snapshot().state,
                 MatterLeast::PluginApi::CallsState::Idle);
        QVERIFY(loader.disableAndUnload());
        QVERIFY(!loader.isEnabled());
    }

    void missingCallsServerEndpoint()
    {
        EmptyConversationHost conversations;
        FakeCallsHost calls;
        calls.configStatus = 404;
        Mattermost::PluginHost loader(
            qEnvironmentVariable("MATTERLEAST_CALLS_PLUGIN_PATH"),
            conversations, &calls);
        QVERIFY(loader.loadAndEnable());
        auto* provider = qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(
            loader.instance());
        QVERIFY(provider);
        QVERIFY(provider->joinCall(QStringLiteral("account-A"), QStringLiteral("channel-A")));
        QTRY_COMPARE_WITH_TIMEOUT(calls.configReplies, 1, 3000);
        QCOMPARE(provider->snapshot().state,
                 MatterLeast::PluginApi::CallsState::Failed);
        QVERIFY(provider->snapshot().errorMessage.contains(QStringLiteral("404")));
        QVERIFY(provider->snapshot().errorMessage.contains(QStringLiteral("/plugins/")));
        QVERIFY(!calls.actions.contains(QStringLiteral("custom_com.mattermost.calls_join")));
        QVERIFY(calls.offers.isEmpty());
        QVERIFY(provider->leaveCall());
        QVERIFY(loader.disableAndUnload());
    }

    void videoDisabledByServerIsExplained()
    {
        EmptyConversationHost conversations;
        FakeCallsHost calls;
        calls.enableVideo = false; // Default in Mattermost Calls.
        Mattermost::PluginHost loader(
            qEnvironmentVariable("MATTERLEAST_CALLS_PLUGIN_PATH"),
            conversations, &calls);
        QVERIFY(loader.loadAndEnable());
        auto* provider = qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(
            loader.instance());
        QVERIFY(provider);
        QVERIFY(provider->joinCall(QStringLiteral("account-A"), QStringLiteral("channel-A")));
        QTRY_COMPARE_WITH_TIMEOUT(calls.configReplies, 1, 3000);

        QWidget* window = nullptr;
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == QLatin1String("callsWindow")) {
                window = widget;
                break;
            }
        }
        QVERIFY(window);
        auto* camera = window->findChild<QToolButton*>(QStringLiteral("callsCamera"));
        auto* cameraDevices = window->findChild<QToolButton*>(
            QStringLiteral("callsCameraDevices"));
        QVERIFY(camera);
        QVERIFY(cameraDevices);
        QVERIFY(camera->isVisible());
        QVERIFY(cameraDevices->isVisible());
        QVERIFY(!camera->isEnabled());
        QVERIFY(!cameraDevices->isEnabled());
        QVERIFY(camera->toolTip().contains(QStringLiteral("EnableVideo")));
        QCOMPARE(cameraDevices->toolTip(), camera->toolTip());
        QVERIFY(provider->leaveCall());
        QVERIFY(loader.disableAndUnload());
    }

    void realRtcdIncomingVideoInCorrectParticipantTile()
    {
        const QString script = qEnvironmentVariable("MATTERLEAST_CALLS_RTCD_RELAY");
        if (script.isEmpty()) QSKIP("Set MATTERLEAST_CALLS_RTCD_RELAY to run live RTCD integration");
        using MatterLeast::PluginApi::CallsState;
        QTemporaryDir state;
        QVERIFY(state.isValid());
        QProcess relay;
        relay.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        struct StopRelay {
            QProcess& process;
            ~StopRelay() {
                process.closeWriteChannel();
                if (!process.waitForFinished(5000)) {
                    process.kill();
                    process.waitForFinished(5000);
                }
            }
        } stopRelay{relay};

        EmptyConversationHost conversations;
        FakeCallsHost calls;
        calls.localConnection = QStringLiteral("matterleast-poc-session-native-bob");
        Mattermost::PluginHost loader(
            qEnvironmentVariable("MATTERLEAST_CALLS_PLUGIN_PATH"), conversations, &calls);
        QVERIFY(loader.loadAndEnable());
        auto* provider = qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(loader.instance());
        QVERIFY(provider);
        struct Cleanup {
            QProcess& relay;
            MatterLeast::PluginApi::CallsProviderInterface* provider;
            Mattermost::PluginHost& loader;
            FakeCallsHost& calls;
            ~Cleanup() {
                QObject::disconnect(&relay, nullptr, nullptr, nullptr);
                // The test callbacks capture local variables declared after
                // this guard. Clear them before any failure-path leave.
                calls.forwardAction = {};
                calls.forwardSdp = {};
                if (provider->snapshot().state != CallsState::Idle) provider->leaveCall();
                loader.disableAndUnload();
            }
        } cleanup{relay, provider, loader, calls};
        const QString account = QStringLiteral("account-A");
        const QString peer = QStringLiteral("matterleast-poc-session-native-alice");
        const QString prefix = QStringLiteral("custom_com.mattermost.calls_");
        const QJsonObject channel{{QStringLiteral("channel_id"), QStringLiteral("channel-A")}};
        bool ready = false;
        QString relayError;
        const auto send = [&](const QJsonObject& message) {
            const QByteArray bytes = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
            return relay.write(bytes) == bytes.size();
        };
        const auto rtc = [&](int type, const QJsonObject& data) {
            return send({{QStringLiteral("command"), QStringLiteral("rtc")},
                         {QStringLiteral("type"), type}, {QStringLiteral("data"), data}});
        };
        QStringList screenStreams;
        calls.forwardSdp = [&](const QJsonObject& description) { return rtc(2, description); };
        calls.forwardAction = [&](const QString& action, const QJsonObject& data) {
            if (action == prefix + QStringLiteral("ice"))
                return rtc(1, QJsonDocument::fromJson(data.value(QStringLiteral("data")).toString().toUtf8()).object());
            if (action == prefix + QStringLiteral("unmute")) return rtc(4, {});
            if (action == prefix + QStringLiteral("screen_on")) {
                const auto payload = QJsonDocument::fromJson(
                    data.value(QStringLiteral("data")).toString().toUtf8()).object();
                screenStreams.append(payload.value(QStringLiteral("screenStreamID")).toString());
                return rtc(5, payload);
            }
            if (action == prefix + QStringLiteral("screen_off")) return rtc(6, {});
            return true;
        };
        connect(&relay, &QProcess::readyReadStandardOutput, this, [&] {
            while (relay.canReadLine()) {
                const auto event = QJsonDocument::fromJson(relay.readLine()).object();
                const auto kind = event.value(QStringLiteral("event")).toString();
                if (kind == QLatin1String("ready")) ready = true;
                else if (kind == QLatin1String("error")) {
                    relayError = event.value(QStringLiteral("message")).toString();
                    qWarning() << relayError;
                } else if (kind == QLatin1String("rtc")) {
                    provider->onServerEvent(account, prefix + QStringLiteral("signal"),
                        {{QStringLiteral("connID"), calls.localConnection},
                         {QStringLiteral("data"), QString::fromUtf8(QJsonDocument(
                             event.value(QStringLiteral("data")).toObject()).toJson(QJsonDocument::Compact))}}, {});
                }
            }
        });
        relay.start(QStringLiteral("/usr/bin/python3"),
                    {script, QStringLiteral("--native-relay"), state.path()});
        QVERIFY(relay.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(ready || !relayError.isEmpty(), 15000);
        QVERIFY2(relayError.isEmpty(), qPrintable(relayError));
        QVERIFY(provider->joinCall(account, QStringLiteral("channel-A")));
        QTRY_VERIFY(calls.actions.contains(prefix + QStringLiteral("join")));
        provider->onServerEvent(account, prefix + QStringLiteral("join"),
                               {{QStringLiteral("connID"), calls.localConnection}}, {});
        const auto participant = [](const QString& session, const QString& user) {
            return QJsonObject{{QStringLiteral("session_id"), session},
                               {QStringLiteral("user_id"), user},
                               {QStringLiteral("unmuted"), true}};
        };
        const QJsonObject call{{QStringLiteral("id"), QStringLiteral("native-rtcd-call")},
                               {QStringLiteral("sessions"), QJsonArray{
                                   participant(calls.localConnection, QStringLiteral("user-A")),
                                   participant(peer, QStringLiteral("remote-user"))}}};
        QJsonObject stateEvent = channel;
        stateEvent.insert(QStringLiteral("call"), QString::fromUtf8(
            QJsonDocument(call).toJson(QJsonDocument::Compact)));
        provider->onServerEvent(account, prefix + QStringLiteral("call_state"), stateEvent, {});
        QTRY_COMPARE_WITH_TIMEOUT(provider->snapshot().state, CallsState::Connected, 20000);
        QWidget* window = nullptr;
        for (QWidget* widget : QApplication::topLevelWidgets())
            if (widget->objectName() == QLatin1String("callsWindow")) window = widget;
        QVERIFY(window);
        const auto videoLabel = [&](const QString& id) -> QLabel* {
            for (auto* tile : window->findChildren<QFrame*>(QStringLiteral("callsParticipantTile")))
                if (tile->property("sessionId").toString() == id)
                    return tile->findChild<QLabel*>(QStringLiteral("callsParticipantVideo"));
            return nullptr;
        };
        auto* remoteVideo = videoLabel(peer);
        auto* localVideo = videoLabel(calls.localConnection);
        QVERIFY(remoteVideo);
        QVERIFY(localVideo);
        const auto hasFrame = [](QLabel* label) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
            return !label->pixmap(Qt::ReturnByValue).isNull();
#else
            return !label->pixmap().isNull();
#endif
        };
        const auto marker = [&](const QString& name) {
            return state.filePath(QStringLiteral("alice-") + name);
        };
        const auto signalPeer = [&](const QString& name) {
            QFile file(marker(name));
            return file.open(QIODevice::WriteOnly);
        };
        QVERIFY(send({{QStringLiteral("command"), QStringLiteral("start-peer")}}));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker(QStringLiteral("remote-1"))), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker(QStringLiteral("publishing"))), 10000);
        const QJsonObject remoteIdentity{{QStringLiteral("userID"), QStringLiteral("remote-user")},
                                         {QStringLiteral("session_id"), peer}};
        provider->onServerEvent(account, prefix + QStringLiteral("user_video_on"), remoteIdentity, channel);
        QVERIFY(signalPeer(QStringLiteral("video-on")));
        // The remote tile must contain an actual decoded pixmap, not just
        // the "Camera on" placeholder. A self-referential MediaMap must not
        // put incoming frames in the local preview.
        QTRY_VERIFY_WITH_TIMEOUT(remoteVideo->isVisible() && hasFrame(remoteVideo), 30000);
        QVERIFY(!hasFrame(localVideo));
        const auto cacheKey = [](QLabel* label) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
            return label->pixmap(Qt::ReturnByValue).cacheKey();
#else
            return label->pixmap().cacheKey();
#endif
        };
        const auto firstFrame = cacheKey(remoteVideo);
        QTRY_VERIFY_WITH_TIMEOUT(cacheKey(remoteVideo) != firstFrame, 10000);

        // A nested camera element posting a real bus error must not
        // destroy the call or its existing remote video/audio.
        auto* camera = window->findChild<QToolButton*>(QStringLiteral("callsCamera"));
        QVERIFY(camera);
        QTRY_VERIFY(camera->isEnabled());
        qputenv("MATTERLEAST_CALLS_TEST_FAKE_VIDEO", "1");
        qputenv("MATTERLEAST_CALLS_TEST_CAMERA_FAILURE", "1");
        camera->click();
        QTRY_VERIFY_WITH_TIMEOUT(!camera->isChecked(), 5000);
        qunsetenv("MATTERLEAST_CALLS_TEST_CAMERA_FAILURE");
        QCOMPARE(provider->snapshot().state, CallsState::Connected);
        // A 4:3 white MJPEG capture with invalid PAR must be pillarboxed,
        // not stretched into 16:9. Exercise the real camera bin.
        camera->click();
        QTRY_VERIFY_WITH_TIMEOUT(camera->isChecked() && hasFrame(localVideo), 10000);
        const auto aspectPreserved = [&] {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
            const QImage preview = localVideo->pixmap(Qt::ReturnByValue).toImage();
#else
            const QImage preview = localVideo->pixmap().toImage();
#endif
            if (preview.width() <= 16 || preview.height() <= 16) return false;
            const auto center = preview.pixelColor(preview.width() / 2, preview.height() / 2);
            const auto edge = preview.pixelColor(preview.width() / 32, preview.height() / 2);
            return center.red() > 200 && center.green() > 200 && center.blue() > 200
                && edge.red() < 32 && edge.green() < 32 && edge.blue() < 32;
        };
        QTRY_VERIFY_WITH_TIMEOUT(aspectPreserved(), 10000);
        camera->click();
        QTRY_VERIFY(!camera->isChecked());
        qunsetenv("MATTERLEAST_CALLS_TEST_FAKE_VIDEO");
        const auto afterCameraFailure = cacheKey(remoteVideo);
        QTRY_VERIFY_WITH_TIMEOUT(cacheKey(remoteVideo) != afterCameraFailure, 10000);

        // Exercise the production screen sender twice on the same peer
        // connection. No real desktop permission or capture in CI.
        qputenv("MATTERLEAST_CALLS_TEST_FAKE_SCREEN", "1");
        struct ScreenEnvironment {
            ~ScreenEnvironment() { qunsetenv("MATTERLEAST_CALLS_TEST_FAKE_SCREEN"); }
        } screenEnvironment;
        // Trigger an ordinary snapshot refresh so the synthetic capability
        // becomes available without special test-only UI entry points.
        provider->onServerEvent(account, prefix + QStringLiteral("call_state"), stateEvent, {});
        auto* screen = window->findChild<QToolButton*>(QStringLiteral("callsShareScreen"));
        QVERIFY(screen);
        QTRY_VERIFY(screen->isEnabled());
        const QJsonObject localIdentity{{QStringLiteral("userID"), QStringLiteral("user-A")},
                                        {QStringLiteral("session_id"), calls.localConnection}};
        for (int attempt = 1; attempt <= 2; ++attempt) {
            screen->click();
            QTRY_COMPARE_WITH_TIMEOUT(screenStreams.size(), attempt, 15000);
            QVERIFY(!screenStreams.last().isEmpty());
            const auto decoded = marker(QStringLiteral("native-screen-%1").arg(attempt));
            // The server knows the screen MSID, but publication is still
            // gated until the authoritative Mattermost event arrives.
            QTest::qWait(400);
            QVERIFY(!QFile::exists(decoded));
            provider->onServerEvent(account, prefix + QStringLiteral("user_screen_on"),
                                    localIdentity, channel);
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(decoded), 15000);
            QCOMPARE(provider->snapshot().state, CallsState::Connected);
            screen->click();
            QTRY_VERIFY(!screen->isChecked());
            provider->onServerEvent(account, prefix + QStringLiteral("user_screen_off"),
                                    localIdentity, channel);
            QCOMPARE(provider->snapshot().state, CallsState::Connected);
        }
        QVERIFY(screenStreams.at(0) != screenStreams.at(1));

        QVERIFY(signalPeer(QStringLiteral("video-off")));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker(QStringLiteral("native-video-off"))), 10000);
        provider->onServerEvent(account, prefix + QStringLiteral("user_video_off"), remoteIdentity, channel);
        QTRY_VERIFY(!remoteVideo->isVisible());
        QVERIFY(signalPeer(QStringLiteral("check-continuity")));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker(QStringLiteral("original-continued"))), 10000);
        QCOMPARE(provider->snapshot().state, CallsState::Connected);
        QVERIFY(signalPeer(QStringLiteral("finish")));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker(QStringLiteral("native-finished"))), 10000);
        QVERIFY2(relayError.isEmpty(), qPrintable(relayError));
        QVERIFY(provider->leaveCall());
    }

    void missingSessionIsNotAConnection()
    {
        EmptyConversationHost conversations;
        FakeCallsHost calls;
        calls.signedIn = false;
        Mattermost::PluginHost loader(
            qEnvironmentVariable("MATTERLEAST_CALLS_PLUGIN_PATH"),
            conversations, &calls);
        QVERIFY(loader.loadAndEnable());
        auto* provider = qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(
            loader.instance());
        QVERIFY(provider);
        QVERIFY(!provider->joinCall(QStringLiteral("account-A"), QStringLiteral("channel-A")));
        QCOMPARE(calls.configRequests, 0);
        QVERIFY(loader.disableAndUnload());
    }
};

// Async Calls HTTP callbacks, websocket events and GStreamer worker notifications
// require QApplication and its event dispatcher, not APPLESS_MAIN.
QTEST_MAIN(CallsGStreamerTest)
#include "CallsGStreamerTest.moc"
