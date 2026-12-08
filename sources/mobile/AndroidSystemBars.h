// SPDX-License-Identifier: MIT
#pragma once

#include <QGuiApplication>
#include <QJniObject>
#include <QObject>
#include <QVariant>

namespace Mattermost {

// Android UI-thread bridge; no media or account ownership here.
class AndroidSystemBars final : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

    Q_INVOKABLE void setImmersive(bool enabled)
    {
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread([enabled]() -> QVariant {
            QJniObject::callStaticMethod<void>(
                "io/github/ri0n/matterleast/MatterLeastActivity", "setMediaImmersive",
                "(Landroid/content/Context;Z)V",
                QNativeInterface::QAndroidApplication::context().object(), jboolean(enabled));
            return {};
        });
    }
};

} // namespace Mattermost
