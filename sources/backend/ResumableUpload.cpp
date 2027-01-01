// SPDX-License-Identifier: MIT
#include "AttachmentUploadService.h"
#include "Backend.h"
#include "NetworkRequest.h"
#include "QByteArrayCreator.h"
#include "Storage.h"
#include "types/BackendUser.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <utility>
#include <QHttpMultiPart>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

namespace Mattermost {
namespace {
constexpr qint64 ChunkSize = 8 * 1024 * 1024;
constexpr qint64 MinimumFirstPart = 5 * 1024 * 1024;

// Keep queued multipart requests cheap, even for many simultaneous videos.
class FileSlice final : public QIODevice {
public:
    FileSlice(const QString& path, qint64 offset, qint64 length, QObject* parent)
        : QIODevice(parent), file(path), start(offset), length(length)
    {
        if (file.open(ReadOnly) && file.seek(start))
            open(ReadOnly | Unbuffered);
    }

    qint64 size() const override { return length; }
    bool seek(qint64 pos) override
    {
        // Qt can rewind multipart bodies and silently replay a POST after
        // remote close. Mattermost appends at the current server offset, so
        // only an explicit GET followed by a fresh slice can safely retry.
        return pos >= this->pos() && pos <= length && file.seek(start + pos) && QIODevice::seek(pos);
    }

private:
    qint64 readData(char* data, qint64 count) override
    {
        return file.read(data, qMin(count, length - pos()));
    }
    qint64 writeData(const char*, qint64) override { return -1; }
    QFile file;
    const qint64 start, length;
};

bool validId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9]{26}$"));
    return pattern.match(id).hasMatch();
}
} // namespace

// Owned by the staged record. Releasing it also invalidates callbacks and timers.
class ResumableUpload final : public QObject {
public:
    ResumableUpload(Backend& owner, const AttachmentUpload& record)
        : backend(owner), channel(record.channelId), user(owner.getStorage().loginUser->id),
          path(record.path), size(record.sourceSize), modified(record.sourceModified)
    {
        retry.setSingleShot(true);
        connect(&retry, &QTimer::timeout, this, &ResumableUpload::synchronize);
        connect(&backend, &Backend::realtimeStreamConfirmed, this, [this] {
            if (retry.isActive())
                retry.start(0);
        });
    }

    std::function<void(QString, QString)> finish;
    HTTPConnector::UploadProgressHandler progress;

    void start()
    {
        // Draft recovery restores paths, not transient composer IDs. Only one
        // live writer may adopt a checkpoint, including across processes.
        const auto account = backend.networkSession().cachePartitionId(user);
        const QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        const QString dir = root + QStringLiteral("/upload-sessions/");
        if (!root.isEmpty() && !account.isEmpty() && QDir().mkpath(dir)) {
            const auto key = QJsonDocument(QJsonArray{account, channel, QFileInfo(path).absoluteFilePath(),
                QString::number(size), QString::number(modified.toMSecsSinceEpoch())}).toJson(QJsonDocument::Compact);
            const auto name = dir + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex());
            lock = std::make_unique<QLockFile>(name + QStringLiteral(".lock"));
            lock->setStaleLockTime(0);
            if (lock->tryLock()) {
                checkpoint = name;
                QFile saved(name);
                if (saved.open(QIODevice::ReadOnly)) {
                    const auto value = QString::fromLatin1(saved.read(27));
                    if (validId(value))
                        session = value;
                }
            }
        }
        synchronize();
    }

private:
    enum class Step { Create, Inspect, Append };

    bool checkSource()
    {
        const QFileInfo file(path);
        auto& storage = backend.getStorage();
        const QString limit = storage.attachmentLimits().error(size);
        if (!file.isFile() || file.size() != size || file.lastModified() != modified) {
            if (!checkpoint.isEmpty()) QFile::remove(checkpoint);
            complete({});
            return false;
        }
        if (!storage.loginUser || storage.loginUser->id != user || !storage.getChannelById(channel)
            || !limit.isEmpty()) {
            complete({}, limit);
            return false;
        }
        return true;
    }

    void complete(QString id, QString error = {})
    {
        if (!id.isEmpty() && !checkpoint.isEmpty())
            QFile::remove(checkpoint);
        if (id.isEmpty() && error.isEmpty())
            error = AttachmentUploadService::tr("Attachment upload failed");
        auto callback = std::move(finish);
        callback(id, error);
    }

    HttpResponseCallback response(Step step)
    {
        return HttpResponseCallback([self = QPointer<ResumableUpload>(this), step](
                const QJsonDocument& doc, const QNetworkReply& reply) {
            if (self)
                self->received(step, doc.object(), reply);
        });
    }

    NetworkRequest makeRequest()
    {
        NetworkRequest request(backend.networkSession(), session.isEmpty()
            ? QStringLiteral("uploads") : QStringLiteral("uploads/") + session);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        request.setTransferTimeout(90000);
#endif
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
        return request;
    }

    void synchronize()
    {
        if (!checkSource()) return;
        if (session.isEmpty()) {
            auto request = makeRequest();
            const QJsonObject json{{"type", "attachment"}, {"channel_id", channel},
                                   {"filename", QFileInfo(path).fileName()}, {"file_size", double(size)}};
            backend.httpTransport().post(request, json, response(Step::Create));
        } else {
            auto request = makeRequest();
            request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
            backend.httpTransport().get(request, response(Step::Inspect));
        }
    }

    qint64 chunkSize() const { return rawParts ? MinimumFirstPart : ChunkSize; }

    void append()
    {
        if (!checkSource()) return;
        const qint64 count = qMin(chunkSize(), size - offset);
        auto request = makeRequest();
        auto multipart = rawParts ? QSharedPointer<QHttpMultiPart>()
                                  : QSharedPointer<QHttpMultiPart>::create(QHttpMultiPart::FormDataType);
        auto* slice = new FileSlice(path, offset, count, multipart.data());
        HTTPConnector::UploadBody body = multipart;
        if (rawParts) {
            // Even a 5 MiB first part exceeds a 5 MiB request cap with multipart framing.
            body = QSharedPointer<QIODevice>(slice);
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/octet-stream"));
            request.setHeader(QNetworkRequest::ContentLengthHeader, count);
        } else {
            QHttpPart part;
            part.setHeader(QNetworkRequest::ContentDispositionHeader, QStringLiteral("form-data; name=\"data\""));
            part.setBodyDevice(slice);
            multipart->append(part);
            request.setFormDataBoundary(*multipart);
        }
        if (!slice->isOpen()) {
            complete({});
            return;
        }
        backend.httpTransport().post(request, body, response(Step::Append),
            [self = QPointer<ResumableUpload>(this), count, base = offset](qint64 sent, qint64 total) {
                if (self && total > 0 && sent >= 0)
                    self->progress(base + count * sent / total, self->size);
            });
    }

    void received(Step step, const QJsonObject& data, const QNetworkReply& reply)
    {
        if (!checkSource()) return;
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 413) {
            if (step == Step::Append && !rawParts) {
                // Never guess how many bytes made it through the proxy.
                rawParts = true;
                synchronize();
                return;
            }
            complete({}, QObject::tr("Attachment rejected: server or proxy upload size limit exceeded."));
            return;
        }
        if (step == Step::Create && (status == 404 || status == 405 || status == 501)) {
            // Older servers only support the original single-request endpoint.
            backend.uploadFile(*backend.getStorage().getChannelById(channel), path, finish, progress);
            return;
        }
        if (step != Step::Create && status == 404 && !recreated) {
            recreated = true;
            session.clear();
            if (!checkpoint.isEmpty()) QFile::remove(checkpoint);
            synchronize();
            return;
        }
        if (reply.error() != QNetworkReply::NoError || status < 200 || status >= 300) {
            const QString reason = data.value("id").toString();
            const bool transient = (status == 0 && reply.error() != QNetworkReply::SslHandshakeFailedError)
                || status == 408 || status == 429 || status >= 500
                || reason == QStringLiteral("app.upload.upload_data.concurrent.app_error")
                || reason == QStringLiteral("app.upload.upload_data.first_part_too_small.app_error");
            // A dropped response may hide a committed write. Never replay an
            // append based on local uploadProgress or the previous offset.
            // Give a sleeping phone time to regain its route. HTTP errors
            // have a shorter budget than a completely unavailable network.
            if (transient && failures < (status == 0 ? 24 : 6)) {
                retry.start(1000 << qMin(failures, 7));
                ++failures;
                return;
            }
            complete({}, data.value("message").toString(reply.errorString()));
            return;
        }

        const auto id = data.value("id").toString();
        if (step == Step::Append) {
            if (status == 204 && size - offset > chunkSize()) {
                offset += chunkSize();
                failures = 0;
                append();
            } else if (status == 200 && size - offset <= chunkSize() && validId(id)) {
                complete(id);
            } else {
                complete({});
            }
            return;
        }

        const double accepted = data.value("file_offset").toDouble(-1);
        if (!validId(id) || (step == Step::Create && accepted != 0)
            || (step == Step::Inspect && id != session)
            || data.value("user_id").toString() != user || data.value("channel_id").toString() != channel
            || data.value("filename").toString() != QFileInfo(path).fileName()
            || data.value("file_size").toDouble() != double(size)
            || accepted < 0 || accepted >= double(size) || double(qint64(accepted)) != accepted) {
            if (!checkpoint.isEmpty()) QFile::remove(checkpoint);
            complete({});
            return;
        }
        session = id;
        offset = qint64(accepted);
        if (step == Step::Create && !checkpoint.isEmpty()) {
            QSaveFile saved(checkpoint);
            if (saved.open(QIODevice::WriteOnly) && saved.write(session.toLatin1()) == session.size())
                saved.commit();
        }
        append();
    }

    Backend& backend;
    const QString channel, user, path;
    const qint64 size;
    const QDateTime modified;
    QString session, checkpoint;
    std::unique_ptr<QLockFile> lock;
    QTimer retry;
    qint64 offset = 0;
    int failures = 0;
    bool rawParts = false;
    bool recreated = false;
};

void AttachmentUploadService::startResumable(AttachmentUpload& upload,
    std::function<void(QString, QString)> finish, std::function<void(qint64, qint64)> progress)
{
    auto job = std::make_shared<ResumableUpload>(backend, upload);
    upload.transfer = job;
    job->finish = std::move(finish);
    job->progress = std::move(progress);
    job->start();
}

} // namespace Mattermost
