// SPDX-License-Identifier: MIT
#include "AndroidSystemBars.h"

#include <QGuiApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QMutex>
#include <QMutexLocker>
#include <QVariant>

namespace {
constexpr auto activityClass = "io/github/ri0n/matterleast/MatterLeastActivity";
QMutex callbackMutex;
Mattermost::AndroidSystemBars* receiver = nullptr;

void reportKeyboardTop(JNIEnv*, jclass, jint pixels)
{
    QMutexLocker lock(&callbackMutex);
    if (receiver)
        QMetaObject::invokeMethod(receiver, [owner = receiver, pixels] {
            owner->updateKeyboardTop(pixels);
        }, Qt::QueuedConnection);
}
}

namespace Mattermost {

AndroidSystemBars::AndroidSystemBars()
{
    QJniEnvironment env;
    const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeKeyboardTopChanged"), const_cast<char*>("(I)V"),
            reinterpret_cast<void*>(reportKeyboardTop)}
    };
    if (!env.registerNativeMethods(activityClass, methods, 1)) {
        qWarning("Could not register Android IME geometry observer");
        return;
    }
    QMutexLocker lock(&callbackMutex);
    receiver = this;
}

AndroidSystemBars::~AndroidSystemBars()
{
    QMutexLocker lock(&callbackMutex);
    receiver = nullptr;
}

void AndroidSystemBars::observeWindow(QWindow* window)
{
    {
        QMutexLocker lock(&callbackMutex);
        if (receiver != this)
            return;
    }
    _window = window;
    // On Android, Qt 6's WId is the Java QtWindow view, not its integer ID.
    const QJniObject view(reinterpret_cast<jobject>(window->winId()));
    if (!view.isValid())
        return;
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([view]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "observeKeyboard",
            "(Landroid/content/Context;Landroid/view/View;)V",
            QNativeInterface::QAndroidApplication::context().object(), view.object());
        return {};
    });
}

void AndroidSystemBars::updateKeyboardTop(int pixels)
{
    if (!_window)
        return;
    const qreal top = pixels < 0 ? -1 : pixels / _window->devicePixelRatio();
    if (_keyboardTop == top)
        return;
    _keyboardTop = top;
    emit keyboardTopChanged();
}

void AndroidSystemBars::setAppearance(const QColor& background, const QColor& header, bool dark)
{
    const jint navigation = static_cast<jint>(background.rgba());
    const jint status = static_cast<jint>(header.rgba());
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([navigation, status, dark]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "setSystemBarTheme",
            "(Landroid/content/Context;IIZ)V",
            QNativeInterface::QAndroidApplication::context().object(), navigation, status, jboolean(dark));
        return {};
    });
}

void AndroidSystemBars::backgroundTask()
{
    // Android owns task visibility. Do not close the Qt window or terminate
    // the process; calls and notifications retain their ordinary lifecycle.
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
        const auto activity = QNativeInterface::QAndroidApplication::context();
        if (activity.isValid())
            activity.callMethod<jboolean>("moveTaskToBack", jboolean(true));
        return {};
    });
}

void AndroidSystemBars::setCallScreenAwake(bool enabled)
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([enabled]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "setCallScreenAwake",
            "(Landroid/content/Context;Z)V",
            QNativeInterface::QAndroidApplication::context().object(), jboolean(enabled));
        return {};
    });
}

void AndroidSystemBars::setImmersive(bool enabled)
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([enabled]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "setMediaImmersive",
            "(Landroid/content/Context;Z)V",
            QNativeInterface::QAndroidApplication::context().object(), jboolean(enabled));
        return {};
    });
}

} // namespace Mattermost
