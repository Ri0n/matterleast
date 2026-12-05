// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "AndroidDownloadFolder.h"
#include <QGuiApplication>
#include <QJniObject>
#include <QVariant>

namespace {
constexpr auto activityClass = "io/github/ri0n/matterleast/MatterLeastActivity";
}

namespace Mattermost {

AndroidDownloadFolder::AndroidDownloadFolder()
{
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
        [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive)
                emit changed();
        });
}

QString AndroidDownloadFolder::selectedFolder()
{
    return QJniObject::callStaticObjectMethod(activityClass, "selectedDownloadFolder",
        "(Landroid/content/Context;)Ljava/lang/String;",
        QNativeInterface::QAndroidApplication::context().object()).toString();
}

QString AndroidDownloadFolder::label() const
{
    const auto uri = selectedFolder();
    if (uri.isEmpty())
        return {};
    return QJniObject::callStaticObjectMethod(activityClass, "downloadFolderLabel",
        "(Ljava/lang/String;)Ljava/lang/String;", QJniObject::fromString(uri).object<jstring>()).toString();
}

void AndroidDownloadFolder::choose()
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
        QJniObject::callStaticMethod<void>(activityClass, "chooseDownloadFolder",
            "(Landroid/content/Context;)V", QNativeInterface::QAndroidApplication::context().object());
        return {};
    });
}

void AndroidDownloadFolder::clear()
{
    QJniObject::callStaticMethod<void>(activityClass, "clearDownloadFolder",
        "(Landroid/content/Context;)V", QNativeInterface::QAndroidApplication::context().object());
    emit changed();
}

bool AndroidDownloadFolder::exportFile(const QString& folder, const QString& path, const QString& name)
{
    return QJniObject::callStaticMethod<jboolean>(activityClass, "exportDownload",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(folder).object<jstring>(),
        QJniObject::fromString(path).object<jstring>(),
        QJniObject::fromString(name).object<jstring>());
}

} // namespace Mattermost
