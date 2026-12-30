// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "AndroidDownloadFolder.h"
#include <QGuiApplication>
#include <QJniObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QThread>
#include <memory>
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

QString AndroidDownloadFolder::destination()
{
    return QJniObject::callStaticObjectMethod(activityClass, "downloadDestination",
        "(Landroid/content/Context;)Ljava/lang/String;",
        QNativeInterface::QAndroidApplication::context().object()).toString();
}

QString AndroidDownloadFolder::label() const
{
    const auto uri = destination();
    if (uri.isEmpty())
        return {};
    return QJniObject::callStaticObjectMethod(activityClass, "downloadFolderLabel",
        "(Ljava/lang/String;)Ljava/lang/String;", QJniObject::fromString(uri).object<jstring>()).toString();
}

bool AndroidDownloadFolder::customFolder() const
{
    return !QJniObject::callStaticObjectMethod(activityClass, "selectedDownloadFolder",
        "(Landroid/content/Context;)Ljava/lang/String;",
        QNativeInterface::QAndroidApplication::context().object()).toString().isEmpty();
}

QString AndroidDownloadFolder::storageUsage() const
{
    const qint64 bytes = AttachmentDownloadIndex::instance().managedBytes();
    return bytes < 0 ? tr("Download index unavailable")
        : tr("Used: %1").arg(QLocale().formattedDataSize(bytes));
}

void AndroidDownloadFolder::recheckStorage()
{
    if (_checking)
        return;
    bool ok = false;
    const auto snapshots = AttachmentDownloadIndex::instance().providerSnapshots(ok);
    if (!ok || snapshots.isEmpty()) {
        _storageStatus = ok ? tr("No indexed downloads to check") : tr("Cannot read the download index");
        emit changed();
        return;
    }
    _checking = true;
    _storageStatus.clear();
    // One worker visits every indexed destination. Only complete listings
    // enter the result, including an explicitly empty list for an empty folder.
    auto listings = std::make_shared<QHash<QString, QSet<QString>>>();
    auto* worker = QThread::create([snapshots, listings] {
        const auto context = QNativeInterface::QAndroidApplication::context();
        for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it) {
            const auto indexed = QJsonDocument(QJsonArray::fromStringList(it.value().keys()))
                                     .toJson(QJsonDocument::Compact);
            const auto result = QJniObject::callStaticObjectMethod(activityClass, "listDownloadDocuments",
                "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                context.object(), QJniObject::fromString(it.key()).object<jstring>(),
                QJniObject::fromString(QString::fromUtf8(indexed)).object<jstring>()).toString();
            const auto listing = QJsonDocument::fromJson(result.toUtf8());
            if (!listing.isArray())
                continue;
            QSet<QString> present;
            const auto entries = listing.array();
            for (const auto& entry : entries) {
                const auto uri = entry.toString();
                if (!uri.startsWith(QLatin1String("content://")) || !it.value().contains(uri))
                    break;
                present.insert(uri);
            }
            if (present.size() == entries.size())
                listings->insert(it.key(), present);
        }
    });
    connect(worker, &QThread::finished, this, [this, snapshots, listings] {
        _checking = false;
        QString error;
        qsizetype checked = 0;
        for (auto it = listings->cbegin(); it != listings->cend(); ++it) {
            if (!AttachmentDownloadIndex::instance().reconcileProvider(
                    it.key(), snapshots.value(it.key()), it.value(), error))
                break;
            ++checked;
        }
        _storageStatus = checked == snapshots.size() ? tr("Download storage updated")
            : tr("Checked %1 of %2 download folders. Unchecked records were kept.")
                  .arg(checked).arg(snapshots.size());
        if (!error.isEmpty())
            _storageStatus += QLatin1Char(' ') + error;
        emit changed();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    emit changed();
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
    const QString& folder, const QString& path, const QString& name, qint64 expectedSize)
{
    const auto result = QJniObject::callStaticObjectMethod(activityClass, "exportDownload",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;",
        QNativeInterface::QAndroidApplication::context().object(),
        QJniObject::fromString(folder).object<jstring>(),
        QJniObject::fromString(path).object<jstring>(),
        QJniObject::fromString(name).object<jstring>(), jlong(expectedSize)).toString().split(QLatin1Char('\n'));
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
