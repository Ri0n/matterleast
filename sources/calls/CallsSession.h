#pragma once

#include <QObject>
#include <QHash>
#include <QDeadlineTimer>
#include <QSet>
#include <QString>
#include <QJsonObject>

#include "CallsMediaEngine.h"
#include "plugins/api/CallsProviderInterface.h"
#include "plugins/api/CallsHostAccessor.h"
#include "plugins/api/PluginInterface.h"

namespace MatterLeast::PluginApi { class CallsHostInterface; }

// One account-qualified Calls session. Neither the frontend nor the concrete
// media library is known here. The host remains the sole signaling transport.
class CallsSession : public QObject,
                     public MatterLeast::PluginApi::CallsProviderInterface,
                     public MatterLeast::PluginApi::CallsHostAccessor,
                     public MatterLeast::PluginApi::PluginInterface
{
    Q_OBJECT
    Q_INTERFACES(MatterLeast::PluginApi::CallsProviderInterface)
    Q_INTERFACES(MatterLeast::PluginApi::CallsHostAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface)
public:
    explicit CallsSession(CallsMediaFactory factory, QObject* parent = nullptr);
    void setCallsHost(MatterLeast::PluginApi::CallsHostInterface* host) override;
    bool enable() override;
    bool disable() override;
    MatterLeast::PluginApi::CallsSnapshot snapshot() const override;
    bool startCall(const QString& accountId, const QString& channelId) override;
    bool joinCall(const QString& accountId, const QString& channelId) override;
    bool leaveCall() override;
    bool declined() const { return declined_; }
    bool retryPending() const { return retryPending_; }
    bool retryDeclinedCall();
    bool setMicrophoneMuted(bool muted) override;
    void onServerEvent(const QString& accountId, const QString& name,
                       const QJsonObject& data, const QJsonObject& broadcast) override;
    void onConnectionChanged(const QString& accountId, bool connected) override;
    void setAudioInputDevice(const QString& id);
    void setVideoInputDevice(const QString& id);
    void requestDevices();
    bool setCameraEnabled(bool enabled);
    bool screenSharingAvailable() const;
    bool screenSharingActive() const { return screenActive_; }
    bool screenSharingPending() const { return screenPending_; }
    bool startScreenSharing(const QString& sourceId);
    void stopScreenSharing();
    QString conversationTitle() const;
    QString localSessionId() const { return originalConnectionId_; }
    void setVideoPresentationEnabled(bool enabled);
    bool participantSpeaking(const QString& sessionId) const { return speaking_.contains(sessionId); }

signals:
    void callOpened();
    void outgoingCallDeclined(const QString& accountId, const QString& channelId,
                              const QString& callId, const QString& postId);
    void snapshotChanged(const MatterLeast::PluginApi::CallsSnapshot& snapshot);
    void devicesChanged(const QList<CallsMediaDevice>& devices,
                        const QString& microphone, const QString& camera);
    void cameraAvailableChanged(bool available, const QString& reason);
    void cameraStateChanged(bool enabled);
    void cameraError(const QString& error);
    void screenSharingChanged();
    void screenSharingError(const QString& error);
    void participantCameraChanged(const QString& sessionId, bool enabled);
    void participantSpeakingChanged(const QString& sessionId, bool speaking);
    void participantHandChanged(const QString& sessionId, bool raised);
    void participantScreenChanged(const QString& sessionId, bool sharing);
    void participantVideoChanged(const QString& sessionId, const QImage& frame);
    void participantScreenVideoChanged(const QString& sessionId, const QImage& frame);

protected:
    MatterLeast::PluginApi::CallsHostInterface* callsHost() const { return host_; }
    bool isEnabled() const { return enabled_; }

private:
    void beginMedia();
    void screenPrepared(quint64 request, const QString& streamId, const QString& error);
    void endScreenSharing(bool announceOff);
    void sendJoin(quint64 generation);
    void fail(const QString& error);
    void finishCall(const QString& serverOutcome = {});
    bool applyTerminalPost(const QJsonObject& post);
    void reconcileTerminalPost();
    void changed();

    CallsMediaFactory factory_;
    MatterLeast::PluginApi::CallsHostInterface* host_ = nullptr;
    MatterLeast::PluginApi::CallsSnapshot snapshot_;
    std::unique_ptr<CallsMediaEngine> engine_;
    QJsonObject iceConfig_;
    QString videoStreamId_;
    QHash<QString, QString> videoMidToSession_;
    QHash<QString, QString> videoSdpMidToSession_;
    QHash<QString, QString> screenSdpMidToSession_;
    QString screenPresenter_;
    QString screenStreamId_;
    quint64 screenRequest_ = 0;
    bool screenPending_ = false;
    bool screenActive_ = false;
    bool screenAnnounced_ = false;
    QSet<QString> speaking_;
    bool videoAvailable_ = false;
    bool videoPresentationEnabled_ = true;
    QString videoUnavailableReason_;
    bool cameraEnabled_ = false;
    bool cameraPending_ = false;
    QString originalConnectionId_;
    QString previousConnectionId_;
    QString callPostId_;
    QString creationCandidate_;
    QString locallyCreatedCallId_;
    bool declineSoundEmitted_ = false;
    bool terminalPostRequestPending_ = false;
    bool declined_ = false;
    bool retryPending_ = false;
    bool joinSent_ = false;
    // One retirement deadline per account; never blocks a new connection ID.
    QHash<QString, QPair<QString, QDeadlineTimer>> retiringConnections_;
    quint64 generation_ = 0;
    bool enabled_ = false;
};
