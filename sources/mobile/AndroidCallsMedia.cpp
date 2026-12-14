// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "AndroidCallsMedia.h"
#include "calls/CallsMediaMap.h"

#include <QGuiApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>
#include <QPermissions>
#include <QTimer>
#include <QUuid>
#include <QVariant>

namespace {
constexpr auto javaClass = "io/github/ri0n/matterleast/CallsWebView";

class AndroidCallsMedia;
QMutex receiverMutex;
AndroidCallsMedia* receiver = nullptr;

QJsonArray iceServers(const QJsonObject& config)
{
    QJsonArray servers;
    for (const auto& value : config.value(QStringLiteral("ICEServersConfigs")).toArray()) {
        const auto server = value.toObject();
        if (server.value(QStringLiteral("urls")).isString()
            || server.value(QStringLiteral("urls")).isArray()) {
            QJsonObject entry{{QStringLiteral("urls"), server.value(QStringLiteral("urls"))}};
            for (const auto& key : {QStringLiteral("username"), QStringLiteral("credential")}) {
                if (server.value(key).isString()) entry.insert(key, server.value(key));
            }
            servers.append(entry);
        }
    }
    for (const auto& value : config.value(QStringLiteral("ICEServers")).toArray()) {
        if (value.isString())
            servers.append(QJsonObject{{QStringLiteral("urls"), value}});
    }
    return servers;
}

QString command(const QString& type, const QJsonValue& value)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("type"), type}, {QStringLiteral("value"), value}
    }).toJson(QJsonDocument::Compact));
}

void closeWeb(const QString& token)
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([token]() -> QVariant {
        QJniObject::callStaticMethod<void>(javaClass, "close", "(Ljava/lang/String;)V",
                                          QJniObject::fromString(token).object<jstring>());
        return {};
    });
}

class AndroidCallsMedia final : public QObject, public CallsMediaEngine
{
public:
    AndroidCallsMedia(QJsonArray servers, bool video, bool receiveScreen, Callbacks cb)
        : servers_(std::move(servers)), video_(video), receiveScreen_(receiveScreen), cb_(std::move(cb)),
          token_(QUuid::createUuid().toString(QUuid::WithoutBraces))
    {
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                updateVideoFrames();
                if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden)
                    send(QStringLiteral("cameraAllowed"), false);
                else if (state == Qt::ApplicationActive)
                    send(QStringLiteral("cameraAllowed"), true);
            });
        deadline_.setSingleShot(true);
        connect(&deadline_, &QTimer::timeout, this, [this] {
            failed(QObject::tr("Android call media connection timed out"));
        });
    }

    ~AndroidCallsMedia() override { close(); }

    void start() override;
    void receiveDescription(const QJsonObject& value) override { send(QStringLiteral("description"), value); }
    void receiveCandidate(const QJsonObject& value) override { send(QStringLiteral("candidate"), value); }
    void setMicrophoneMuted(bool value) override { send(QStringLiteral("mute"), value); }
    void requestDevices() override {}
    void setAudioInputDevice(const QString&) override {}
    void setVideoInputDevice(const QString& id) override {
        if (id == QLatin1String("switch") && qGuiApp->applicationState() == Qt::ApplicationActive)
            send(QStringLiteral("switchCamera"), true);
    }
    void setCameraEnabled(bool enabled) override {
        if (enabled && (qGuiApp->applicationState() != Qt::ApplicationActive
            || qGuiApp->checkPermission(QCameraPermission{}) != Qt::PermissionStatus::Granted)) {
            if (cb_.camera) cb_.camera(false, QObject::tr("Camera permission or foreground access unavailable"));
            return;
        }
        send(QStringLiteral("camera"), enabled);
    }
    void setCameraPublishing(bool enabled) override {
        send(QStringLiteral("cameraPublishing"), enabled && qGuiApp->applicationState() == Qt::ApplicationActive);
    }

    bool screenSharingSupported() const override { return receiveScreen_; }
    void prepareScreen(const QString&, quint64 request) override {
        if (!active_ || qGuiApp->applicationState() != Qt::ApplicationActive) {
            if (cb_.screen) cb_.screen(request, {}, QObject::tr("Return to the call before sharing your screen"));
            return;
        }
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
            [token = token_, request = QString::number(request)]() -> QVariant {
                QJniObject::callStaticMethod<void>(javaClass, "requestScreen",
                    "(Ljava/lang/String;Ljava/lang/String;)V",
                    QJniObject::fromString(token).object<jstring>(),
                    QJniObject::fromString(request).object<jstring>());
                return {};
            });
    }
    void setScreenPublishing(bool enabled) override {
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
            [token = token_, enabled]() -> QVariant {
                QJniObject::callStaticMethod<void>(javaClass, "publishScreen",
                    "(Ljava/lang/String;Z)V", QJniObject::fromString(token).object<jstring>(),
                    jboolean(enabled));
                return {};
            });
    }
    void stopScreen() override {
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
            [token = token_]() -> QVariant {
                QJniObject::callStaticMethod<void>(javaClass, "stopScreen",
                    "(Ljava/lang/String;)V", QJniObject::fromString(token).object<jstring>());
                return {};
            });
    }

    void setVideoPresentationEnabled(bool enabled) override {
        if (presentationEnabled_ == enabled) return;
        presentationEnabled_ = enabled;
        updateVideoFrames();
    }

    const QString& token() const { return token_; }

    void handleMediaEvent(const QString& payload)
    {
        if (!active_) return;
        const QJsonObject message = QJsonDocument::fromJson(payload.toUtf8()).object();
        const auto type = message.value(QStringLiteral("type")).toString();
        const auto value = message.value(QStringLiteral("value"));
        if (type == QLatin1String("description") && value.isObject()) {
            cb_.description(value.toObject());
        } else if (type == QLatin1String("candidate") && value.isObject()) {
            cb_.candidate(value.toObject());
        } else if (type == QLatin1String("connected") && !connected_) {
            connected_ = true;
            deadline_.stop();
            QJniObject::callStaticMethod<void>(javaClass, "mediaConnected", "(Ljava/lang/String;)V",
                QJniObject::fromString(token_).object<jstring>());
            cb_.connected();
        } else if (type == QLatin1String("camera")) {
            const auto object = value.toObject();
            if (cb_.camera) cb_.camera(object.value(QStringLiteral("enabled")).toBool(),
                                      object.value(QStringLiteral("error")).toString());
        } else if (type == QLatin1String("screen")) {
            const auto object = value.toObject();
            bool valid = false;
            const auto request = object.value(QStringLiteral("request")).toString().toULongLong(&valid);
            if (valid && cb_.screen)
                cb_.screen(request, object.value(QStringLiteral("stream")).toString(),
                           object.value(QStringLiteral("error")).toString());
        } else if (type == QLatin1String("cameraSwitched")) {
            if (cb_.devices) cb_.devices({}, {}, value.toString());
        } else if (type == QLatin1String("videoStream")) {
            if (cb_.videoStream) cb_.videoStream(value.toString());
        } else if (type == QLatin1String("mediaMap")) {
            const auto encoded = value.toString().toLatin1();
            if (encoded.size() > 87400) return;
            const auto mapping = decodeRtcdVideoMediaMap(QByteArray::fromBase64(encoded));
            if (!mapping.isEmpty() && cb_.mediaMap) cb_.mediaMap(mapping);
        } else if (type == QLatin1String("videoFrame")) {
            if (!cb_.videoFrame) return;
            const auto object = value.toObject();
            const auto mid = object.value(QStringLiteral("mid")).toString();
            const auto encoded = object.value(QStringLiteral("jpeg")).toString().toLatin1();
            if (mid.isEmpty() || mid.size() > 32 || encoded.size() > 350000) return;
            if (encoded.isEmpty()) {
                cb_.videoFrame(mid, {});
                return;
            }
            if (!videoFramesEnabled()) return;
            const auto image = QImage::fromData(QByteArray::fromBase64(encoded), "JPEG");
            if (!image.isNull() && image.width() <= 1280 && image.height() <= 1280)
                cb_.videoFrame(mid, image);
        } else if (type == QLatin1String("hangup")) {
            if (cb_.hangup) cb_.hangup();
        } else if (type == QLatin1String("error")) {
            failed(value.toString());
        }
    }

private:
    void failed(const QString& error)
    {
        close();
        cb_.error(error.isEmpty() ? QObject::tr("Android call media failed") : error);
    }

    void close()
    {
        deadline_.stop();
        {
            QMutexLocker lock(&receiverMutex);
            if (receiver == this) receiver = nullptr;
        }
        if (!active_) return;
        active_ = false;
        closeWeb(token_);
    }

    bool videoFramesEnabled() const
    {
        return (video_ || receiveScreen_) && presentationEnabled_
            && qGuiApp->applicationState() == Qt::ApplicationActive;
    }

    void updateVideoFrames()
    {
        send(QStringLiteral("videoFrames"), videoFramesEnabled());
    }

    void send(const QString& type, const QJsonValue& value)
    {
        if (!active_) return;
        const auto payload = command(type, value);
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
            [token = token_, payload]() -> QVariant {
                QJniObject::callStaticMethod<void>(javaClass, "send",
                    "(Ljava/lang/String;Ljava/lang/String;)V",
                    QJniObject::fromString(token).object<jstring>(),
                    QJniObject::fromString(payload).object<jstring>());
                return {};
            });
    }

    QJsonArray servers_;
    bool video_ = false;
    bool receiveScreen_ = false;
    bool presentationEnabled_ = true;
    Callbacks cb_;
    const QString token_;
    QTimer deadline_;
    bool active_ = false;
    bool connected_ = false;
};

void nativeEvent(JNIEnv*, jclass, jstring tokenValue, jstring eventValue)
{
    const auto token = QJniObject(tokenValue).toString();
    const auto event = QJniObject(eventValue).toString();
    QMutexLocker lock(&receiverMutex);
    if (receiver && receiver->token() == token)
        QMetaObject::invokeMethod(receiver, [owner = receiver, event] {
            owner->handleMediaEvent(event);
        }, Qt::QueuedConnection);
}

void AndroidCallsMedia::start()
{
    QJniEnvironment env;
    const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeEvent"),
         const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;)V"),
         reinterpret_cast<void*>(nativeEvent)}
    };
    if (!env.registerNativeMethods(javaClass, methods, 1)) {
        failed(QObject::tr("Could not initialize Android media bridge"));
        return;
    }
    {
        QMutexLocker lock(&receiverMutex);
        Q_ASSERT(!receiver);
        receiver = this;
    }
    active_ = true;
    deadline_.start(25000);
    const auto payload = command(QStringLiteral("start"), QJsonObject{
        {QStringLiteral("iceServers"), servers_}, {QStringLiteral("video"), video_},
        {QStringLiteral("videoFrames"), videoFramesEnabled()}});
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
        [token = token_, payload]() -> QVariant {
            QJniObject::callStaticMethod<void>(javaClass, "open",
                "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)V",
                QNativeInterface::QAndroidApplication::context().object(),
                QJniObject::fromString(token).object<jstring>(),
                QJniObject::fromString(payload).object<jstring>());
            return {};
        });
}
} // namespace

CallsMediaFactory androidCallsMediaFactory()
{
    return {
        []() -> QString {
            if (qGuiApp->checkPermission(QMicrophonePermission{}) != Qt::PermissionStatus::Granted)
                return QObject::tr("Microphone permission is required for a call");
            return {};
        },
        [] { return QString(); },
        [](QObject*, const QJsonObject& config, bool video,
           CallsMediaEngine::Callbacks cb) -> std::unique_ptr<CallsMediaEngine> {
            return std::make_unique<AndroidCallsMedia>(iceServers(config), video,
                config.value(QStringLiteral("AllowScreenSharing")).toBool(true), std::move(cb));
        }
    };
}
