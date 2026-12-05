// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QGuiApplication>
#include <QJniObject>
#include <QVariant>

namespace Mattermost {

class AndroidRtcProbe final : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    Q_INVOKABLE void open()
    {
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
            QJniObject::callStaticMethod<void>("io/github/ri0n/matterleast/RtcProbeActivity",
                "open", "(Landroid/content/Context;)V",
                QNativeInterface::QAndroidApplication::context().object());
            return {};
        });
    }
};

} // namespace Mattermost
