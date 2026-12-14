#pragma once

#include <functional>
#include <memory>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "CallsMediaDevice.h"

class QObject;

// Internal media boundary; not part of the native plugin ABI. Callbacks are
// delivered on the owning Qt thread and must be cancelled on destruction.
class CallsMediaEngine
{
public:
    using DescriptionHandler = std::function<void(const QJsonObject&)>;
    using CandidateHandler = std::function<void(const QJsonObject&)>;
    using ErrorHandler = std::function<void(const QString&)>;
    using ConnectedHandler = std::function<void()>;
    using DevicesHandler = std::function<void(const QList<CallsMediaDevice>&,
                                               const QString& selectedMicrophone,
                                               const QString& selectedCamera)>;
    using CameraHandler = std::function<void(bool enabled, const QString& error)>;
    using VideoFrameHandler = std::function<void(const QString& streamMid, const QImage&)>;
    using MediaMapHandler = std::function<void(const QHash<QString, QString>& midToSession)>;
    using VideoStreamHandler = std::function<void(const QString& streamId)>;
    using ScreenHandler = std::function<void(quint64 request, const QString& streamId, const QString& error)>;


    struct Callbacks {
        DescriptionHandler description;
        CandidateHandler candidate;
        ErrorHandler error;
        ConnectedHandler connected;
        DevicesHandler devices;
        CameraHandler camera;
        VideoFrameHandler videoFrame;
        MediaMapHandler mediaMap;
        VideoStreamHandler videoStream;
        std::function<void()> hangup = {};
        ScreenHandler screen = {};
    };

    virtual ~CallsMediaEngine() = default;
    virtual void start() = 0;
    virtual void receiveDescription(const QJsonObject& description) = 0;
    virtual void receiveCandidate(const QJsonObject& candidate) = 0;
    virtual void setMicrophoneMuted(bool muted) = 0;
    virtual void requestDevices() = 0;
    virtual void setAudioInputDevice(const QString& id) = 0;
    virtual void setVideoInputDevice(const QString& id) = 0;
    virtual void setCameraEnabled(bool enabled) = 0;
    virtual void setCameraPublishing(bool enabled) = 0;
    // A new share prepares a fresh sender; report its negotiated MSID before
    // the session announces screen_on. Never transmit until publication.
    virtual bool screenSharingSupported() const { return false; }
    virtual void prepareScreen(const QString&, quint64) {}
    virtual void setScreenPublishing(bool) {}
    virtual void stopScreen() {}
    // Presentation only; does not change RTP subscriptions or camera capture.
    virtual void setVideoPresentationEnabled(bool) {}
};

struct CallsMediaFactory {
    std::function<QString()> checkRuntime;
    std::function<QString()> checkVideoRuntime;
    std::function<std::unique_ptr<CallsMediaEngine>(QObject*, const QJsonObject&,
                                                     bool, CallsMediaEngine::Callbacks)> create;
};
