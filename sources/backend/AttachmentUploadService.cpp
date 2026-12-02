#include "AttachmentUploadService.h"

#include <utility>
#include <memory>
#include <QTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

#include <QUuid>
#include <QPointer>

#include "Backend.h"
#include "Storage.h"
#include "UploadTrace.h"
#include "types/BackendChannel.h"

namespace Mattermost {

namespace {
QString localAttachmentDirectory(const QString& name)
{
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return root.isEmpty() ? QString() : QDir(root).filePath(name);
}
} // namespace

QString AttachmentUploadService::newClipboardFilePath()
{
    const QString directory = localAttachmentDirectory(QStringLiteral("clipboard-attachments"));
    if (directory.isEmpty() || !QDir().mkpath(directory))
        return {};
    return QDir(directory).filePath(QStringLiteral("clipboard-image-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".png"));
}

bool AttachmentUploadService::isManagedLocalFile(const QString& path)
{
    const QFileInfo info(path);
    if (!info.isAbsolute())
        return false;
    const QString directory = QDir::cleanPath(info.absolutePath());
    // Recognize only filenames produced by the app, never arbitrary files
    // selected by a user. Voice recorder UUID names predate this helper.
    static const QRegularExpression clipboardPattern(QStringLiteral(
        "^clipboard-image-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\.png$"));
    static const QRegularExpression voicePattern(QStringLiteral(
        "^voice-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\\.[a-z0-9]+$"));
    return (directory == QDir::cleanPath(localAttachmentDirectory(QStringLiteral("clipboard-attachments")))
            && clipboardPattern.match(info.fileName()).hasMatch())
        || (directory == QDir::cleanPath(localAttachmentDirectory(QStringLiteral("voice-recordings")))
            && voicePattern.match(info.fileName()).hasMatch());
}

void AttachmentUploadService::removeManagedLocalFile(const QString& path)
{
    if (isManagedLocalFile(path))
        QFile::remove(path);
}

AttachmentUploadService& AttachmentUploadService::instance(Backend& backend)
{
    return backend.attachmentUploads();
}

AttachmentUploadService::AttachmentUploadService(Backend& backendInstance)
    : QObject(&backendInstance)
    , backend(backendInstance)
{
}

QString AttachmentUploadService::stage(BackendChannel& channel,
                                       const QString& path,
                                       const QString& requestedUploadId)
{
    if (&channel.storage != &backend.getStorage() || channel.id.isEmpty() || path.isEmpty()) {
        return {};
    }

    const QString uploadId = requestedUploadId.isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
        : requestedUploadId;

    const auto existing = uploads.constFind(uploadId);
    if (existing != uploads.cend()
        && existing->channelId == channel.id
        && existing->path == path) {
        return uploadId;
    }

    AttachmentUpload upload;
    upload.id = uploadId;
    upload.channelId = channel.id;
    upload.path = path;
    uploads.insert(uploadId, std::move(upload));
    start(uploadId);
    return uploadId;
}

const AttachmentUpload* AttachmentUploadService::upload(
    const QString& uploadId) const
{
    const auto it = uploads.constFind(uploadId);
    return it == uploads.cend() ? nullptr : &it.value();
}

bool AttachmentUploadService::retry(const QString& uploadId)
{
    auto it = uploads.find(uploadId);
    if (it == uploads.end() || it->state != AttachmentUploadState::Failed) {
        return false;
    }
    start(uploadId);
    return true;
}

void AttachmentUploadService::release(const QString& uploadId)
{
    if (!uploadId.isEmpty()) {
        uploads.remove(uploadId);
    }
}

void AttachmentUploadService::resolveBatch(
    BackendChannel& channel, QList<PendingAttachment> attachments,
    QObject& receiver, BatchCallback callback)
{
    if (!callback)
        return;
    if (&channel.storage != &backend.getStorage()) {
        callback({}, tr("Conversation is no longer available"));
        return;
    }
    // An observer, not another upload owner. Queued evaluation permits stage()
    // and retry() to emit synchronously without observing half a batch.
    auto* observer = new QObject(this);
    const QPointer<QObject> guard(observer);
    const QPointer<BackendChannel> channelGuard(&channel);
    auto pending = std::make_shared<QList<PendingAttachment>>(std::move(attachments));
    auto completion = std::make_shared<BatchCallback>(std::move(callback));
    const auto finish = [guard, pending, completion](const QString& error) {
        if (!guard || !*completion)
            return;
        auto done = std::move(*completion);
        *completion = {};
        guard->deleteLater();
        done(*pending, error);
    };
    connect(&receiver, &QObject::destroyed, observer, [guard, completion] {
        *completion = {};
        if (guard)
            guard->deleteLater();
    });
    connect(&backend, &Backend::sessionEnding, observer, [guard, completion] {
        *completion = {};
        if (guard)
            guard->deleteLater();
    });
    connect(&channel, &QObject::destroyed, observer, [finish, this] {
        finish(tr("Conversation is no longer available"));
    });
    const auto evaluate = [this, pending, completion, channelGuard, finish] {
        if (!*completion)
            return;
        if (!channelGuard) {
            finish(tr("Conversation is no longer available"));
            return;
        }
        bool waiting = false;
        QString error;
        for (auto& attachment : *pending) {
            if (!attachment.fileId.isEmpty())
                continue;
            const auto* record = upload(attachment.uploadId);
            if (!record || record->channelId != channelGuard->id
                || record->path != attachment.path) {
                error = tr("Attachment upload could not be started");
            } else if (record->state == AttachmentUploadState::Ready) {
                attachment.fileId = record->fileId;
            } else if (record->state == AttachmentUploadState::Failed) {
                if (error.isEmpty())
                    error = record->error.isEmpty() ? tr("Attachment upload failed") : record->error;
            } else {
                waiting = true;
            }
        }
        if (!waiting)
            finish(error);
    };
    connect(this, &AttachmentUploadService::changed, observer,
            [evaluate](const QString&) { evaluate(); }, Qt::QueuedConnection);
    for (auto& attachment : *pending) {
        if (!attachment.fileId.isEmpty())
            continue;
        const auto* existing = upload(attachment.uploadId);
        if (!existing || existing->channelId != channel.id || existing->path != attachment.path)
            attachment.uploadId = stage(channel, attachment.path, attachment.uploadId);
        else if (existing->state == AttachmentUploadState::Failed)
            retry(attachment.uploadId);
    }
    QTimer::singleShot(0, observer, evaluate);
}

void AttachmentUploadService::start(const QString& uploadId)
{
    auto it = uploads.find(uploadId);
    if (it == uploads.end()) {
        return;
    }

    BackendChannel* channel =
        backend.getStorage().getChannelById(it->channelId);
    if (!channel) {
        it->state = AttachmentUploadState::Failed;
        it->fileId.clear();
        it->error = tr("Conversation is no longer available");
        it->generation = ++nextGeneration;
        emit changed(uploadId);
        return;
    }

    it->state = AttachmentUploadState::Uploading;
    it->fileId.clear();
    it->error.clear();
    it->bytesSent = 0;
    it->bytesTotal = 0;
    it->progressPercent = -1;
    const quint64 generation = it->generation = ++nextGeneration;
    const QString path = it->path;
    qCInfo(lcUploadTrace).nospace()
        << "ATTACHMENT_UPLOAD_START id=" << uploadId
        << " generation=" << generation
        << " channel=" << it->channelId
        << " file=" << path;
    emit changed(uploadId);

    QPointer<AttachmentUploadService> guard(this);
    backend.uploadFile(
        *channel, path,
        [guard, uploadId, generation](QString fileId, QString errorText) {
            AttachmentUploadService* service = guard.data();
            if (!service) {
                return;
            }
            auto current = service->uploads.find(uploadId);
            if (current == service->uploads.end()
                || current->generation != generation) {
                return;
            }

            current->fileId = fileId;
            current->error = errorText.trimmed();
            current->state = fileId.isEmpty()
                ? AttachmentUploadState::Failed
                : AttachmentUploadState::Ready;
            if (current->state == AttachmentUploadState::Ready
                && current->bytesTotal > 0) {
                current->bytesSent = current->bytesTotal;
                current->progressPercent = 100;
            }
            if (current->state == AttachmentUploadState::Ready) {
                qCInfo(lcUploadTrace).nospace()
                    << "ATTACHMENT_UPLOAD_READY id=" << uploadId
                    << " generation=" << generation
                    << " file=" << current->path
                    << " fileId=" << current->fileId;
            } else {
                qCWarning(lcUploadTrace).nospace()
                    << "ATTACHMENT_UPLOAD_FAILED id=" << uploadId
                    << " generation=" << generation
                    << " file=" << current->path
                    << " error=" << current->error;
            }
            emit service->changed(uploadId);
        },
        [guard, uploadId, generation](qint64 sent, qint64 total) {
            AttachmentUploadService* service = guard.data();
            if (!service) {
                return;
            }
            auto current = service->uploads.find(uploadId);
            if (current == service->uploads.end()
                || current->generation != generation
                || current->state != AttachmentUploadState::Uploading) {
                return;
            }

            const qint64 normalizedTotal = qMax<qint64>(0, total);
            const qint64 normalizedSent = normalizedTotal > 0
                ? qBound<qint64>(0, sent, normalizedTotal)
                : qMax<qint64>(0, sent);
            const int percent = normalizedTotal > 0
                ? static_cast<int>((normalizedSent * 100) / normalizedTotal)
                : -1;

            current->bytesSent = normalizedSent;
            current->bytesTotal = normalizedTotal;
            if (current->progressPercent == percent) {
                return;
            }
            current->progressPercent = percent;
            emit service->progressChanged(uploadId);
        });
}

} // namespace Mattermost
