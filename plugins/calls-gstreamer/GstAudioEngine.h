#pragma once

#include <functional>
#include <memory>

#include <QImage>
#include <QJsonObject>
#include <QHash>
#include <QList>
#include "sources/calls/CallsMediaEngine.h"
#include <QString>
#include <QStringList>

class QObject;

// One local PeerConnection per Mattermost Calls participant, with one
// independent RTP decoder branch for each incoming SFU audio track.
// Gst/GLib types and lifetime are private: none cross the Qt plugin ABI.
class GstAudioEngine final : public CallsMediaEngine
{
public:

    GstAudioEngine(QObject* receiver, DescriptionHandler onDescription,
                   CandidateHandler onCandidate, ErrorHandler onError,
                   ConnectedHandler onConnected, QStringList iceServers,
                   DevicesHandler onDevices = {},
                   CameraHandler onCamera = {},
                   VideoFrameHandler onVideoFrame = {},
                   MediaMapHandler onMediaMap = {},
                   VideoStreamHandler onVideoStream = {},
                   bool enableVideo = false, bool receiveScreen = false,
                   ScreenHandler onScreen = {});
    ~GstAudioEngine() override;
    GstAudioEngine(const GstAudioEngine&) = delete;
    GstAudioEngine& operator=(const GstAudioEngine&) = delete;

    static QString checkRuntime();
    static QString checkVideoRuntime();
    static QString checkScreenReceiveRuntime();
    void start() override;
    void receiveDescription(const QJsonObject& description) override;
    void receiveCandidate(const QJsonObject& candidate) override;
    void setMicrophoneMuted(bool muted) override;
    void requestDevices() override;
    void setAudioInputDevice(const QString& id) override;
    void setVideoInputDevice(const QString& id) override;
    void setCameraEnabled(bool enabled) override;
    void setCameraPublishing(bool enabled) override;
    bool screenSharingSupported() const override;
    void prepareScreen(const QString& sourceId, quint64 request) override;
    void setScreenPublishing(bool enabled) override;
    void stopScreen() override;
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};
