#pragma once

#include <QObject>
#include <QHash>
#include <QString>
#include <QJsonObject>

#include "CallsMediaEngine.h"
#include "plugins/api/CallsProviderInterface.h"

namespace MatterLeast::PluginApi { class CallsHostInterface; }

// One account-qualified Calls session. Neither the frontend nor the concrete
// media library is known here. The host remains the sole signaling transport.
class CallsSession : public QObject, public MatterLeast::PluginApi::CallsProviderInterface
{
    Q_OBJECT
public:
    explicit CallsSession(CallsMediaFactory factory, QObject* parent = nullptr);
    void setCallsHost(MatterLeast::PluginApi::CallsHostInterface* host);
    bool enable();
    bool disable();
    MatterLeast::PluginApi::CallsSnapshot snapshot() const override;
    bool startCall(const QString& accountId, const QString& channelId) override;
    bool joinCall(const QString& accountId, const QString& channelId) override;
    bool leaveCall() override;
    bool setMicrophoneMuted(bool muted) override;
    void onServerEvent(const QString& accountId, const QString& name,
                       const QJsonObject& data, const QJsonObject& broadcast) override;
    void onConnectionChanged(const QString& accountId, bool connected) override;
    void setAudioInputDevice(const QString& id);
    void setVideoInputDevice(const QString& id);
    void requestDevices();
    bool setCameraEnabled(bool enabled);

signals:
    void callOpened();
    void snapshotChanged(const MatterLeast::PluginApi::CallsSnapshot& snapshot);
    void devicesChanged(const QList<CallsMediaDevice>& devices,
                        const QString& microphone, const QString& camera);
    void cameraAvailableChanged(bool available, const QString& reason);
    void cameraStateChanged(bool enabled);
    void participantCameraChanged(const QString& sessionId, bool enabled);
    void participantSpeakingChanged(const QString& sessionId, bool speaking);
    void participantHandChanged(const QString& sessionId, bool raised);
    void participantScreenChanged(const QString& sessionId, bool sharing);
    void participantVideoChanged(const QString& sessionId, const QImage& frame);

protected:
    MatterLeast::PluginApi::CallsHostInterface* callsHost() const { return host_; }
    bool isEnabled() const { return enabled_; }

private:
    void beginMedia();
    void fail(const QString& error);
    void changed();

    CallsMediaFactory factory_;
    MatterLeast::PluginApi::CallsHostInterface* host_ = nullptr;
    MatterLeast::PluginApi::CallsSnapshot snapshot_;
    std::unique_ptr<CallsMediaEngine> engine_;
    QJsonObject iceConfig_;
    QString videoStreamId_;
    QHash<QString, QString> videoMidToSession_;
    bool videoAvailable_ = false;
    QString videoUnavailableReason_;
    bool cameraEnabled_ = false;
    bool cameraPending_ = false;
    QString originalConnectionId_;
    QString previousConnectionId_;
    quint64 generation_ = 0;
    bool enabled_ = false;
};
