// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "AndroidNotifications.h"
#include "MobileController.h"
#include "backend/Backend.h"
#include "plugins/PluginManager.h"
#include "chat-area/QuotedReplyFormat.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDateTime>
#include <QGuiApplication>
#include <QJniObject>
#include <QJniEnvironment>
#include <QMutex>
#include <QMutexLocker>
#include <QUuid>
#include <QTimer>
#include <jni.h>
#include <utility>

namespace {
constexpr auto activityClass = "io/github/ri0n/matterleast/CallNotifications";
constexpr auto telecomClass = "io/github/ri0n/matterleast/CallsConnectionService";

void telecomAction(const char* action, const QString& token)
{
    QJniObject::callStaticMethod<void>(telecomClass, action, "(Ljava/lang/String;)V",
        QJniObject::fromString(token).object<jstring>());
}
QMutex callbackMutex;
Mattermost::AndroidNotifications* receiver = nullptr;

// Android's UI thread only enqueues a token; all session validation and
// navigation run in the Qt thread. Destruction disconnects the native entry.
void notificationOpened(JNIEnv*, jclass, jstring value)
{
    const auto token = QJniObject(value).toString();
    QMutexLocker lock(&callbackMutex);
    if (receiver)
        QMetaObject::invokeMethod(receiver, [owner = receiver, token] {
            owner->opened(token);
        }, Qt::QueuedConnection);
}

bool postNotification(const QString& token, const QString& title, const QString& text, int timeout)
{
    return QJniObject::callStaticMethod<jboolean>(activityClass, "postNotification",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)Z",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(token).object<jstring>(),
        QJniObject::fromString(title.left(240)).object<jstring>(),
        QJniObject::fromString(text.left(400)).object<jstring>(), jint(timeout));
}

void cancelNotification(const QString& token)
{
    QJniObject::callStaticMethod<void>(activityClass, "cancelNotification",
        "(Landroid/content/Context;Ljava/lang/String;)V",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(token).object<jstring>());
}
}

namespace Mattermost {

AndroidNotifications::AndroidNotifications(MobileController& controller, PluginManager& plugins)
    : controller_(controller), plugins_(plugins)
{
    connect(&plugins_, &PluginManager::callsSnapshotChanged, this, &AndroidNotifications::syncTelecom);
    QJniEnvironment env;
    const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeOpened"), const_cast<char*>("(Ljava/lang/String;)V"),
            reinterpret_cast<void*>(notificationOpened)}
    };
    if (!env.registerNativeMethods(activityClass, methods, 1))
        qWarning("Could not register Android notification tap handler");
    {
        QMutexLocker lock(&callbackMutex);
        receiver = this;
    }
    // Queue the actual navigation behind MobileController's resume handler.
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
        [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) return;
            for (auto it = callDeadlines_.cbegin(); it != callDeadlines_.cend(); ++it) {
                if (it.key() == telecomToken_)
                    QJniObject::callStaticMethod<void>(telecomClass, "presentIncoming",
                        "(Ljava/lang/String;Z)V", QJniObject::fromString(it.key()).object<jstring>(), jboolean(true));
                else
                    cancelNotification(it.key());
            }
            QMetaObject::invokeMethod(this, [this] { consumeOpen(); }, Qt::QueuedConnection);
        });
    QJniObject::callStaticMethod<void>(activityClass, "initializeNotifications",
        "(Landroid/content/Context;)V", QNativeInterface::QAndroidApplication::context().object());
}

AndroidNotifications::~AndroidNotifications()
{
    {
        QMutexLocker lock(&callbackMutex);
        receiver = nullptr;
    }
    if (!telecomToken_.isEmpty()) telecomAction("finish", telecomToken_);
    for (const auto& token : order_)
        cancelNotification(token);
}

void AndroidNotifications::deliver(const QString& title, const QString& body,
                                   const NotificationTarget& target, int callTimeoutMs)
{
    if (!target.isValid() || (!target.callId.isEmpty() && callTimeoutMs <= 0))
        return;
    const auto text = QuotedReplyFormat::compactText(QuotedReplyFormat::stripFallback(body), false);
    // Reuse an admitted call across Activity visibility transitions.
    // Ordinary WebSocket replay must not create a second notification.
    for (auto it = targets_.cbegin(); it != targets_.cend(); ++it) {
        const auto& existing = it.value();
        if (existing.accountSession != target.accountSession || existing.postId != target.postId
            || existing.callId != target.callId) continue;
        if (!target.callId.isEmpty() && !expiredCall(it.key())) {
            if (it.key() == telecomToken_) {
                QJniObject::callStaticMethod<void>(telecomClass, "presentIncoming",
                    "(Ljava/lang/String;Z)V", QJniObject::fromString(it.key()).object<jstring>(), jboolean(false));
            } else {
                const auto remaining = callDeadlines_.value(it.key()) - QDateTime::currentMSecsSinceEpoch();
                if (remaining > 0)
                    postNotification(it.key(), title, text, int(qMin<qint64>(remaining, callTimeoutMs)));
            }
        }
        return;
    }
    const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    int telecom = 0;
    if (!target.callId.isEmpty()) {
        telecom = QJniObject::callStaticMethod<jint>(telecomClass, "reportIncoming",
            "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)I",
            QNativeInterface::QAndroidApplication::context().object(),
            QJniObject::fromString(token).object<jstring>(),
            QJniObject::fromString(title.left(240)).object<jstring>(),
            QJniObject::fromString(text.left(400)).object<jstring>(), jint(callTimeoutMs));
        qInfo() << "CALL_TELECOM_ADMISSION" << telecom;
        if (telecom == 2) {
            // Telecom declined admission, not the user. The shared pending
            // invitation remains available for foreground presentation.
            return;
        }
        if (telecom == 1) {
            telecomToken_ = token;
            telecomJoining_ = false;
            telecomConnected_ = false;
        }
    }
    const bool posted = telecom == 1 || postNotification(token, title, text, callTimeoutMs);
    if (!posted)
        return;
    remember(token, target, callTimeoutMs);
}

void AndroidNotifications::deliverMissedCall(const QString& title, const QString& body,
                                             const NotificationTarget& target)
{
    // A missed call uses the normal navigation token, with no ringing
    // deadline or Telecom actions. The Java adapter selects its own channel.
    deliver(title, body, target, -1);
}

bool AndroidNotifications::adoptCold(const QString& token, const NotificationTarget& target)
{
    if (token.isEmpty() || !target.isValid() || target.callId.isEmpty()) return false;
    if (token == telecomToken_) {
        const auto existing = targets_.value(token);
        return existing.accountSession == target.accountSession && existing.callId == target.callId;
    }
    if (!telecomToken_.isEmpty()) return false;
    const int remaining = QJniObject::callStaticMethod<jint>(telecomClass, "adoptCold",
        "(Ljava/lang/String;Z)I", QJniObject::fromString(token).object<jstring>(),
        jboolean(qGuiApp->applicationState() == Qt::ApplicationActive));
    if (remaining <= 0) return false;
    telecomToken_ = token;
    telecomJoining_ = false;
    telecomConnected_ = false;
    remember(token, target, remaining);
    return true;
}

void AndroidNotifications::remember(const QString& token, const NotificationTarget& target, int remaining)
{
    targets_.insert(token, target);
    order_.append(token);
    if (!target.callId.isEmpty()) {
        callDeadlines_.insert(token, QDateTime::currentMSecsSinceEpoch() + remaining);
        QTimer::singleShot(remaining, Qt::PreciseTimer, this, [this, token] {
            if (expiredCall(token)) remove(token);
        });
    }
    // Ordinary message bursts must not evict the live Telecom handle.
    while (order_.size() > 32)
        remove(order_.front() == telecomToken_ ? order_.at(1) : order_.front());
}

void AndroidNotifications::remove(const QString& token)
{
    const auto key = token; // May reference order_.front().
    if (key == telecomToken_) {
        telecomAction("finish", key);
        telecomToken_.clear();
        telecomJoining_ = false;
        telecomConnected_ = false;
    }
    targets_.remove(key);
    callDeadlines_.remove(key);
    order_.removeAll(key);
    if (pendingOpen_ == key) {
        pendingOpen_.clear();
        pendingAction_.clear();
    }
    cancelNotification(key);
}

void AndroidNotifications::clearSession(const QObject& session)
{
    const auto tokens = order_;
    for (const auto& token : tokens) {
        const auto target = targets_.value(token);
        if (!target.accountSession || target.accountSession.data() == &session)
            remove(token);
    }
}

void AndroidNotifications::clearCall(const QObject& session, const QString& callId)
{
    // PluginManager closes an invitation as soon as the shared session starts
    // connecting. Keep its Telecom handle until that session actually ends.
    syncTelecom();
    const auto tokens = order_;
    for (const auto& token : tokens) {
        const auto target = targets_.value(token);
        if (target.accountSession.data() == &session && target.callId == callId
            && !(token == telecomToken_ && telecomJoining_))
            remove(token);
    }
}

void AndroidNotifications::syncTelecom()
{
    if (telecomToken_.isEmpty()) return;
    const auto token = telecomToken_;
    const auto target = targets_.value(token);
    auto* backend = qobject_cast<Backend*>(target.accountSession.data());
    if (!backend) { remove(token); return; }
    using MatterLeast::PluginApi::CallsState;
    const auto snapshot = plugins_.callsSnapshot();
    const bool matching = snapshot.accountId == plugins_.accountId(*backend)
        && snapshot.channelId == target.channelId
        && (snapshot.callId.isEmpty() || snapshot.callId == target.callId);
    if (matching && (snapshot.state == CallsState::Connecting || snapshot.state == CallsState::Connected)) {
        if (!telecomJoining_) {
            telecomJoining_ = true;
            callDeadlines_.remove(token);
            cancelNotification(token);
            telecomAction("connecting", token);
        }
        if (snapshot.state == CallsState::Connected && snapshot.callId == target.callId
            && !telecomConnected_) {
            telecomConnected_ = true;
            telecomAction("connected", token);
        }
    } else if (telecomJoining_) {
        remove(token);
    }
}

bool AndroidNotifications::expiredCall(const QString& token) const
{
    const auto deadline = callDeadlines_.constFind(token);
    return deadline != callDeadlines_.cend() && deadline.value() <= QDateTime::currentMSecsSinceEpoch();
}

void AndroidNotifications::opened(const QString& value)
{
    if (value == QLatin1String("push")) {
        emit pushOpened();
        return;
    }
    const auto token = value.section(QLatin1Char(':'), 0, 0);
    const auto action = value.section(QLatin1Char(':'), 1);
    if (expiredCall(token)) { remove(token); return; }
    const auto target = targets_.value(token);
    if (action == QLatin1String("unavailable")) {
        // Release only the failed native presentation, never dismiss the call.
        if (target.isValid() && !target.callId.isEmpty() && !telecomJoining_)
            remove(token);
        return;
    }
    if (token == telecomToken_ && telecomJoining_
        && (action == QLatin1String("hangup") || action == QLatin1String("decline"))) {
        remove(token);
        if (auto* backend = qobject_cast<Backend*>(target.accountSession.data()))
            plugins_.leaveCall(plugins_.accountId(*backend));
        return;
    }
    if (!target.isValid() || (!action.isEmpty()
        && (target.callId.isEmpty() || (action != QLatin1String("accept")
                                       && action != QLatin1String("decline")))))
        return;
    if (action == QLatin1String("decline")) {
        // Rejecting a call needs neither a visible Activity nor microphone permission.
        remove(token);
        emit callActionRequested(target, action);
        return;
    }
    pendingOpen_ = token;
    pendingAction_ = action;
    // Do not navigate until Qt has resumed; reject stale/forged tokens.
    QMetaObject::invokeMethod(this, [this] { consumeOpen(); }, Qt::QueuedConnection);
}

void AndroidNotifications::consumeOpen()
{
    if (QGuiApplication::applicationState() != Qt::ApplicationActive || pendingOpen_.isEmpty())
        return;
    const auto token = pendingOpen_;
    if (expiredCall(token)) { remove(token); return; }
    const auto target = targets_.value(token);
    const auto action = pendingAction_;
    if (token == telecomToken_) {
        pendingOpen_.clear();
        pendingAction_.clear();
        cancelNotification(token);
    } else {
        remove(token);
    }
    if (!target.isValid()) return;
    if (!target.callId.isEmpty()) emit callActionRequested(target, action);
    else controller_.openNotificationTarget(target);
}

void AndroidNotifications::requestFullScreenPermission()
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "requestFullScreenPermission",
            "(Landroid/content/Context;)V", QNativeInterface::QAndroidApplication::context().object());
        return {};
    });
}

void AndroidNotifications::requestPermission()
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "requestNotificationPermission",
            "(Landroid/content/Context;)V", QNativeInterface::QAndroidApplication::context().object());
        return {};
    });
}

} // namespace Mattermost
