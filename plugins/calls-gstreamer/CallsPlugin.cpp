#include <memory>
#include <utility>
#include <QJsonArray>
#include <QUrl>
#include <QMessageBox>
#include <QPointer>
#include "ScreenSharePicker.h"

#include "CallsWindow.h"
#include "GstAudioEngine.h"
#include "sources/calls/CallsSession.h"
#include "plugins/api/CallsHostAccessor.h"
#include "plugins/api/ConversationAccessor.h"
#include "plugins/api/ConversationAccessingHost.h"
#include "plugins/api/CallsHostInterface.h"
#include "plugins/api/ConversationMenuInterface.h"
#include "plugins/api/PluginInterface.h"

namespace {

QStringList iceServerUrls(const QJsonObject& config)
{
    QStringList urls;
    auto appendUrl = [&urls](QString url, const QString& user,
                             const QString& password) {
        const bool turn = url.startsWith(QLatin1String("turn:"))
            || url.startsWith(QLatin1String("turns:"));
        if (turn || url.startsWith(QLatin1String("stun:"))) {
            if (!url.contains(QLatin1String("://"))) {
                const int colon = url.indexOf(QLatin1Char(':'));
                url.insert(colon + 1, QLatin1String("//"));
            }
            QUrl parsed(url);
            if (turn) {
                // GStreamer expects credentials in the TURN URI, whereas
                // browsers receive username/credential as separate fields.
                if (!user.isEmpty()) parsed.setUserName(user);
                if (!password.isEmpty()) parsed.setPassword(password);
            }
            if (!parsed.isValid() || parsed.host().isEmpty()) return;
            url = parsed.toString(QUrl::FullyEncoded);
        }
        urls.push_back(url);
    };

    for (const QJsonValue& entry : config.value(QStringLiteral("ICEServersConfigs")).toArray()) {
        const QJsonObject server = entry.toObject();
        const QString user = server.value(QStringLiteral("username")).toString();
        const QString password = server.value(QStringLiteral("credential")).toString();
        const QJsonValue value = server.value(QStringLiteral("urls"));
        if (value.isString()) {
            appendUrl(value.toString(), user, password);
        } else {
            for (const QJsonValue& url : value.toArray()) {
                if (url.isString()) appendUrl(url.toString(), user, password);
            }
        }
    }
    // Older servers also advertise ICEServers as a list without credentials.
    for (const QJsonValue& value : config.value(QStringLiteral("ICEServers")).toArray()) {
        if (value.isString()) appendUrl(value.toString(), {}, {});
    }
    urls.removeDuplicates();
    return urls;
}


CallsMediaFactory gstFactory()
{
    return {
        GstAudioEngine::checkRuntime,
        GstAudioEngine::checkVideoRuntime,
        [](QObject* owner, const QJsonObject& config, bool video,
           CallsMediaEngine::Callbacks cb) -> std::unique_ptr<CallsMediaEngine> {
            return std::make_unique<GstAudioEngine>(
                owner, std::move(cb.description), std::move(cb.candidate),
                std::move(cb.error), std::move(cb.connected), iceServerUrls(config),
                std::move(cb.devices), std::move(cb.camera), std::move(cb.videoFrame),
                std::move(cb.mediaMap), std::move(cb.videoStream), video,
                config.value(QStringLiteral("AllowScreenSharing")).toBool(true)
                    && GstAudioEngine::checkScreenReceiveRuntime().isEmpty(),
                std::move(cb.screen));
        }
    };
}

} // namespace

class CallsGStreamerPlugin final
    : public CallsSession
    , public MatterLeast::PluginApi::ConversationAccessor
    , public MatterLeast::PluginApi::ConversationMenuInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "CallsPlugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::ConversationAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::ConversationMenuInterface)

public:
    CallsGStreamerPlugin() : CallsSession(gstFactory())
    {
        connect(this, &CallsSession::callOpened, this, &CallsGStreamerPlugin::showCallWindow);
        connect(&screenPicker_, &ScreenSharePicker::ready, this, [this](const QString& id) {
            if (!startScreenSharing(id)) screenPicker_.stop();
            refreshScreenControls();
        });
        connect(&screenPicker_, &ScreenSharePicker::stopped, this, [this] {
            stopScreenSharing();
            refreshScreenControls();
        });
        connect(&screenPicker_, &ScreenSharePicker::selectingChanged, this,
                [this] { refreshScreenControls(); });
        connect(&screenPicker_, &ScreenSharePicker::failed, this,
                [this](const QString& reason) { showScreenError(reason); });
        connect(this, &CallsSession::screenSharingError, this,
                [this](const QString& reason) { showScreenError(reason); });
        connect(this, &CallsSession::screenSharingChanged, this, [this] {
            if (!screenSharingActive() && !screenSharingPending() && screenPicker_.active())
                screenPicker_.stop();
            if (screenPicker_.selecting() && !screenSharingAvailable())
                screenPicker_.stop();
            refreshScreenControls();
        });
    }

    void setConversationAccessingHost(MatterLeast::PluginApi::ConversationAccessingHost*) override {}

    bool disable() override
    {
        if (!CallsSession::disable()) return false;
        screenPicker_.stop();
        window_.reset(); // Destroy Qt widgets before QPluginLoader unloads code.
        return true;
    }

    QList<QVariantHash> conversationMenuActions(
        const QString& conversationId, const QString& threadRootId) const override
    {
        using MatterLeast::PluginApi::CallsState;
        const QString selectedAccountId = callsHost() ? callsHost()->selectedAccountId() : QString();
        if (!isEnabled() || selectedAccountId.isEmpty()
            || !callsHost()->authenticated(selectedAccountId) || !threadRootId.isEmpty()) {
            return {};
        }
        const bool active = !MatterLeast::PluginApi::canStartCall(snapshot().state);
        if (active && (selectedAccountId != snapshot().accountId
                       || conversationId != snapshot().channelId)) return {};
        return {{
            {QStringLiteral("id"), active ? QStringLiteral("calls.leave")
                                           : QStringLiteral("calls.join")},
            {QStringLiteral("text"), active ? tr("Leave audio call")
                                             : tr("Join or start audio call")},
            {QStringLiteral("enabled"), !active || snapshot().state != CallsState::Leaving},
            {QStringLiteral("separatorBefore"), true}
        }};
    }

    void conversationMenuActionTriggered(
        const QString& actionId, const QString& conversationId,
        const QString&, bool) override
    {
        if (actionId == QLatin1String("calls.join") && callsHost()) {
            joinCall(callsHost()->selectedAccountId(), conversationId);
        }
        if (actionId == QLatin1String("calls.leave") && callsHost()
            && callsHost()->selectedAccountId() == snapshot().accountId
            && conversationId == snapshot().channelId) {
            leaveCall();
        }
    }

private:
    void showScreenError(const QString& reason)
    {
        if (!window_) return;
        auto* message = new QMessageBox(QMessageBox::Warning, tr("Screen sharing"),
            reason, QMessageBox::Ok, window_.get());
        message->setTextFormat(Qt::PlainText);
        message->setAttribute(Qt::WA_DeleteOnClose);
        message->open();
    }

    static bool syntheticScreen()
    {
        return qEnvironmentVariableIntValue("MATTERLEAST_CALLS_TEST_FAKE_AUDIO") == 1
            && qEnvironmentVariableIntValue("MATTERLEAST_CALLS_TEST_FAKE_SCREEN") == 1;
    }

    void refreshScreenControls()
    {
        if (window_)
            window_->setScreenState(screenSharingAvailable()
                && (syntheticScreen() || ScreenSharePicker::available()),
                screenSharingPending() || screenPicker_.selecting(), screenSharingActive());
    }

    void showCallWindow()
    {
        if (!window_) {
            window_ = std::make_unique<CallsWindow>(
                [this](bool muted) { return setMicrophoneMuted(muted); },
                [this] { leaveCall(); },
                callsHost() ? callsHost()->localUserId(snapshot().accountId) : QString());
            window_->setMicrophoneDeviceHandlers(
                [this](const QString& id) {
                    setAudioInputDevice(id);
                },
                [this] {
                    requestDevices();
                });
            window_->setCameraHandlers(
                [this](bool enabled) {
                    return setCameraEnabled(enabled);
                },
                [this](const QString& id) {
                    setVideoInputDevice(id);
                });
            window_->setRetryHandler([this] { retryDeclinedCall(); });
            window_->setScreenHandler([this] {
                if (screenPicker_.selecting() || screenPicker_.active()) {
                    screenPicker_.stop();
                } else if (screenSharingPending() || screenSharingActive()) {
                    stopScreenSharing();
                } else if (screenSharingAvailable()) {
                    if (syntheticScreen())
                        startScreenSharing(QStringLiteral("test-screen"));
                    else if (ScreenSharePicker::available())
                        screenPicker_.select(window_.get());
                }
                refreshScreenControls();
            });
            connect(this, &CallsSession::snapshotChanged, window_.get(),
                    [this](const auto& state) {
                window_->updateSnapshot(state, declined(), retryPending());
                if (state.state != MatterLeast::PluginApi::CallsState::Connected)
                    screenPicker_.stop();
                refreshScreenControls();
            });
            connect(this, &CallsSession::devicesChanged, window_.get(),
                    [this](const auto& devices, const QString& microphone, const QString& camera) {
                window_->setMicrophoneDevices(devices, microphone);
                window_->setCameraDevices(devices, camera);
            });
            connect(this, &CallsSession::cameraAvailableChanged, window_.get(), &CallsWindow::setCameraAvailable);
            connect(this, &CallsSession::cameraStateChanged, window_.get(), &CallsWindow::setCameraState);
            connect(this, &CallsSession::participantCameraChanged, window_.get(), &CallsWindow::setParticipantCameraState);
            connect(this, &CallsSession::participantSpeakingChanged, window_.get(), &CallsWindow::setParticipantSpeaking);
            connect(this, &CallsSession::participantHandChanged, window_.get(), &CallsWindow::setParticipantHandRaised);
            connect(this, &CallsSession::participantScreenChanged, window_.get(), &CallsWindow::setParticipantScreenSharing);
            connect(this, &CallsSession::participantVideoChanged, window_.get(), &CallsWindow::setParticipantVideo);
            connect(this, &CallsSession::participantScreenVideoChanged, window_.get(),
                    &CallsWindow::setParticipantScreenVideo);
        }
        QString title;
        if (callsHost()) {
            title = callsHost()->conversationDisplayName(snapshot().accountId,
                                                    snapshot().channelId);
        }
        window_->showForCall(snapshot(), title);
        refreshScreenControls();
    }

    std::unique_ptr<CallsWindow> window_;
    ScreenSharePicker screenPicker_;
};

#include "CallsPlugin.moc"
