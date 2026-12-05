// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "AndroidNotifications.h"
#include "MobileController.h"
#include "chat-area/QuotedReplyFormat.h"

#include <QCoreApplication>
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
constexpr auto activityClass = "io/github/ri0n/matterleast/MatterLeastActivity";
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

void cancelNotification(const QString& token)
{
    QJniObject::callStaticMethod<void>(activityClass, "cancelNotification",
        "(Landroid/content/Context;Ljava/lang/String;)V",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(token).object<jstring>());
}
}

namespace Mattermost {

AndroidNotifications::AndroidNotifications(MobileController& controller)
    : controller_(controller)
{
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
            if (state == Qt::ApplicationActive)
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
    for (const auto& token : order_)
        cancelNotification(token);
}

void AndroidNotifications::deliver(const QString& title, const QString& body,
                                   const NotificationTarget& target, int callTimeoutMs)
{
    if (!target.isValid() || (!target.callId.isEmpty() && callTimeoutMs <= 0))
        return;
    // WebSocket replay must not create another notification for the same post.
    for (const auto& existing : std::as_const(targets_)) {
        if (existing.accountSession == target.accountSession
            && existing.postId == target.postId && existing.callId == target.callId)
            return;
    }
    const auto token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto text = QuotedReplyFormat::compactText(QuotedReplyFormat::stripFallback(body), false);
    const bool posted = QJniObject::callStaticMethod<jboolean>(activityClass, "postNotification",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)Z",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(token).object<jstring>(),
        QJniObject::fromString(title.left(240)).object<jstring>(),
        QJniObject::fromString(text.left(400)).object<jstring>(),
        jint(callTimeoutMs));
    if (!posted)
        return;
    targets_.insert(token, target);
    order_.append(token);
    if (!target.callId.isEmpty()) {
        callDeadlines_.insert(token, QDateTime::currentMSecsSinceEpoch() + callTimeoutMs);
        QTimer::singleShot(callTimeoutMs, this, [this, token] {
            if (targets_.contains(token)) remove(token);
        });
    }
    // Bound both the process-local navigation capabilities and OS entries.
    while (order_.size() > 32)
        remove(order_.front());
}

void AndroidNotifications::remove(const QString& token)
{
    const auto key = token; // May reference order_.front().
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
    const auto tokens = order_;
    for (const auto& token : tokens) {
        const auto target = targets_.value(token);
        if (target.accountSession.data() == &session && target.callId == callId)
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
    const auto token = value.section(QLatin1Char(':'), 0, 0);
    const auto action = value.section(QLatin1Char(':'), 1);
    if (expiredCall(token)) { remove(token); return; }
    const auto target = targets_.value(token);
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
    remove(token);
    if (!target.isValid()) return;
    if (!target.callId.isEmpty()) emit callActionRequested(target, action);
    else controller_.openNotificationTarget(target);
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
