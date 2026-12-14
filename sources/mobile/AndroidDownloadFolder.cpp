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

AttachmentDownloadIndex::ProviderDocument AndroidDownloadFolder::exportFile(
    const QString& folder, const QString& path, const QString& name)
{
    const auto result = QJniObject::callStaticObjectMethod(activityClass, "exportDownload",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(folder).object<jstring>(),
        QJniObject::fromString(path).object<jstring>(),
        QJniObject::fromString(name).object<jstring>()).toString().split(QLatin1Char('\n'));
    if (result.size() != 3)
        return {};
    bool valid = false;
    const auto size = result.at(2).toLongLong(&valid);
    const auto digest = QByteArray::fromHex(result.at(1).toLatin1());
    if (!valid || size < 0 || digest.size() != 32 || result.first().isEmpty())
        return {};
    return {result.first(), digest, size};
}

bool AndroidDownloadFolder::restoreFile(const QString& folder,
    const AttachmentDownloadIndex::ProviderDocument& document, const QString& path)
{
    return QJniObject::callStaticMethod<jboolean>(activityClass, "restoreDownload",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;JLjava/lang/String;)Z",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(folder).object<jstring>(),
        QJniObject::fromString(document.uri).object<jstring>(),
        QJniObject::fromString(path).object<jstring>(), jlong(document.size),
        QJniObject::fromString(QString::fromLatin1(document.digest.toHex())).object<jstring>());
}

bool AndroidDownloadFolder::openFile(const QString& folder, const QString& uri)
{
    return QJniObject::callStaticMethod<jboolean>(activityClass, "openDownload",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)Z",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(folder).object<jstring>(),
        QJniObject::fromString(uri).object<jstring>());
}

} // namespace Mattermost
