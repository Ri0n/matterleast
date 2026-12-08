#include "AttachmentService.h"

#include <utility>

#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSharedPointer>
#include <QPointer>
#include <QTimer>

#include "Backend.h"
#include "PostCacheService.h"
#include "AttachmentCacheFiles.h"
#include "HttpResponseCallback.h"
#include "NetworkRequest.h"
#include "NetworkSessionCookieJar.h"

namespace Mattermost {

AttachmentService::AttachmentService(QObject* parent)
    : QObject(parent)
{
    // The streaming manager is separate: QSaveFile receives chunks without
    // holding an entire attachment in RAM. Cookies belong to the session.
    downloadManager.setCookieJar(new NetworkSessionCookieJar(&downloadManager));
    connect(&cacheWatcher, &QFileSystemWatcher::directoryChanged, this,
        [this](const QString&) { emit mediaAvailabilityChanged(QString()); });
}

AttachmentService::~AttachmentService()
{
    cancelRequests();
}

void AttachmentService::setBackend(Backend* session)
{
    if (backend == session) return;
    disconnect(sessionEndingConnection);
    backend.clear();
    cancelRequests();
    backend = session;
    if (session)
        sessionEndingConnection = connect(session, &Backend::sessionEnding, this,
            [this, session] { detachBackend(*session); });
    emit sessionChanged();
}

void AttachmentService::detachBackend(Backend& session)
{
    if (backend == &session)
        setBackend(nullptr);
}

void AttachmentService::setCacheContext(PostCacheService& cache, const QString& server, const QString& userId)
{
    if (postCache == &cache && cacheServer == server && cacheUserId == userId)
        return;
    ++accountGeneration;
    pendingMetadata.clear();
    metadataReadScheduled = false;
    mediaDurations.clear();
    localFiles.clear();
    postCache = &cache;
    cacheServer = server;
    cacheUserId = userId;
    if (!cacheWatcher.directories().isEmpty())
        cacheWatcher.removePaths(cacheWatcher.directories());
    cacheDirectory = cache.attachmentDirectory();
    // One directory watch, never one watch per message. It also handles
    // eviction by a different account worker and OS cache clearing.
    if (!cacheDirectory.isEmpty() && AttachmentCacheFiles::prepareDirectory(
            QDir(cacheDirectory).filePath(QStringLiteral("placeholder"))))
        cacheWatcher.addPath(cacheDirectory);
    emit accountDataCleared();
}

void AttachmentService::clearSessionState()
{
    setBackend(nullptr);
    ++accountGeneration;
    localFiles.clear();
    mediaDurations.clear();
    pendingMetadata.clear();
    metadataReadScheduled = false;
    postCache = nullptr;
    cacheServer.clear();
    cacheUserId.clear();
    if (!cacheWatcher.directories().isEmpty())
        cacheWatcher.removePaths(cacheWatcher.directories());
    cacheDirectory.clear();
    emit accountDataCleared();
}

void AttachmentService::cancelRequests()
{
    ++sessionGeneration;
    pendingCallbacks.clear();

    // A streaming response must not commit a partial file or dispatch the
    // completion of a retired session to a surviving presentation.
    QList<QPointer<QNetworkReply>> replies;
    for (auto* reply : downloadManager.findChildren<QNetworkReply*>(
             QString(), Qt::FindDirectChildrenOnly))
        replies.append(QPointer<QNetworkReply>(reply));
    for (const auto& reply : replies) {
        if (!reply) continue;
        QObject::disconnect(reply.data(), nullptr, this, nullptr);
        reply->abort();
        reply->deleteLater();
    }
    downloadManager.clearAccessCache();
}

qint64 AttachmentService::mediaDuration(const QString& fileId) const
{
    const auto* duration = mediaDurations.object(fileId);
    return duration ? *duration : 0;
}

void AttachmentService::requestMediaMetadata(const QString& fileId)
{
    if (!postCache || cacheServer.isEmpty() || cacheUserId.isEmpty() || fileId.isEmpty()
        || mediaDurations.contains(fileId) || pendingMetadata.contains(fileId))
        return;
    pendingMetadata.insert(fileId);
    if (!metadataReadScheduled) {
        metadataReadScheduled = true;
        const auto generation = accountGeneration;
        QTimer::singleShot(0, this, [this, generation] {
            if (generation == accountGeneration)
                loadPendingMetadata();
        });
    }
}

void AttachmentService::loadPendingMetadata()
{
    if (!postCache || pendingMetadata.isEmpty()) {
        metadataReadScheduled = false;
        return;
    }
    const QStringList batch = QStringList(pendingMetadata.values()).mid(0, 256);
    const auto generation = accountGeneration;
    const QPointer<AttachmentService> guard(this);
    postCache->loadAttachmentMetadata(cacheServer, cacheUserId, batch,
        [guard, generation, batch](const QJsonObject& rows) {
            if (!guard || guard->accountGeneration != generation)
                return;
            for (const auto& id : batch) {
                guard->pendingMetadata.remove(id);
                // A decoder can deliver newer data while SQLite is reading.
                if (guard->mediaDurations.contains(id) || !rows.contains(id))
                    continue;
                const auto duration = qint64(rows.value(id).toObject().value(QStringLiteral("duration_ms")).toDouble());
                guard->mediaDurations.insert(id, new qint64(qMax<qint64>(0, duration)));
                if (duration > 0)
                    emit guard->mediaDurationChanged(id);
                if (!guard || guard->accountGeneration != generation)
                    return;
            }
            guard->loadPendingMetadata();
        });
}

void AttachmentService::rememberMediaDuration(const QString& fileId, qint64 duration)
{
    if (fileId.isEmpty() || duration <= 0 || mediaDuration(fileId) == duration)
        return;
    mediaDurations.insert(fileId, new qint64(duration));
    if (postCache)
        postCache->storeAttachmentMetadata(cacheServer, cacheUserId, fileId,
                                           {{QStringLiteral("duration_ms"), double(duration)}});
    emit mediaDurationChanged(fileId);
}

QString AttachmentService::mediaCachePath(const QString& fileId, const QString& fileName) const
{
    return AttachmentCacheFiles::path(cacheDirectory, cacheServer, cacheUserId, fileId, fileName);
}

bool AttachmentService::mediaCached(const QString& fileId, const QString& fileName, qint64 expectedSize) const
{
    return AttachmentCacheFiles::valid(mediaCachePath(fileId, fileName), expectedSize > 0 ? expectedSize : -1);
}

AttachmentService::MediaFileLease AttachmentService::leaseMediaFile(const QString& path) const
{
    // Only our private directory participates in cache eviction. User-owned
    // saved files retain their existing lifetime and validation contract.
    if (cacheDirectory.isEmpty() || path.isEmpty()
        || QFileInfo(path).absolutePath() != QDir(cacheDirectory).absolutePath()
        || !AttachmentCacheFiles::managedName(QFileInfo(path).fileName())
        || !AttachmentCacheFiles::prepareDirectory(path))
        return {};
    return AttachmentCacheFiles::pin(path);
}

bool AttachmentService::rememberCachedMedia(const QString& fileId, const QString& fileName,
                                            const QString& path, qint64 expectedSize)
{
    if (path.isEmpty() || path != mediaCachePath(fileId, fileName))
        return false;
    if (!AttachmentCacheFiles::valid(path, expectedSize)) {
        // An incomplete/mismatched original must not become a cached hit.
        QFile::remove(path);
        emit mediaAvailabilityChanged(fileId);
        return false;
    }
    AttachmentCacheFiles::touch(path);
    if (postCache)
        postCache->storeAttachmentMetadata(cacheServer, cacheUserId, fileId,
            {{QStringLiteral("cache_file"), QFileInfo(path).fileName()},
             {QStringLiteral("cached_bytes"), double(QFileInfo(path).size())}});
    emit mediaAvailabilityChanged(fileId);
    return true;
}

void AttachmentService::rememberLocalFile(const QString& fileId, const QString& path)
{
    const QFileInfo file(path);
    if (fileId.isEmpty() || !file.isFile() || !file.isReadable()) return;

    const QString absolutePath = file.absoluteFilePath();
    auto& entries = localFiles[fileId];
    for (auto it = entries.begin(); it != entries.end();) {
        if (it->path == absolutePath) {
            it = entries.erase(it);
        } else {
            ++it;
        }
    }
    entries.prepend({absolutePath, file.size(), file.lastModified()});
    // Repeated saves of one attachment should not grow the session indefinitely.
    if (entries.size() > 8) entries.resize(8);
}

QString AttachmentService::localFilePath(const QString& fileId, qint64 expectedSize,
                                         const QString& preferredPath)
{
    auto found = localFiles.find(fileId);
    if (found == localFiles.end()) return {};

    const QString preferred = preferredPath.isEmpty()
        ? QString() : QFileInfo(preferredPath).absoluteFilePath();
    auto& entries = found.value();
    QString fallback;
    for (auto it = entries.begin(); it != entries.end();) {
        const QFileInfo file(it->path);
        if (!file.isFile() || !file.isReadable() || file.size() != it->size
            || file.lastModified() != it->modified) {
            it = entries.erase(it);
            continue;
        }
        if (expectedSize < 0 || file.size() == expectedSize) {
            if (preferred.isEmpty() || it->path == preferred) return it->path;
            if (fallback.isEmpty()) fallback = it->path;
        }
        ++it;
    }
    if (entries.isEmpty()) localFiles.erase(found);
    return fallback;
}

void AttachmentService::retrieveFile(const QString& fileId, Callback callback)
{
    if (fileId.isEmpty()) {
        QTimer::singleShot(0, this, [callback = std::move(callback)] {
            if (callback) {
                callback(QByteArray());
            }
        });
        return;
    }

    retrieve(QStringLiteral("files/") + fileId, std::move(callback));
}

void AttachmentService::downloadFile(const QString& fileId, DownloadCallback callback)
{
    if (fileId.isEmpty()) {
        if (callback) callback({}, tr("Missing file ID"));
        return;
    }
    retrieveChecked(QStringLiteral("files/") + fileId, std::move(callback));
}

void AttachmentService::retrievePreview(const QString& fileId, Callback callback)
{
    if (fileId.isEmpty()) {
        QTimer::singleShot(0, this, [callback = std::move(callback)] {
            if (callback) {
                callback(QByteArray());
            }
        });
        return;
    }

    retrieve(QStringLiteral("files/") + fileId + QStringLiteral("/preview"),
             std::move(callback));
}

void AttachmentService::retrieveThumbnail(const QString& fileId, Callback callback)
{
    if (fileId.isEmpty()) {
        QTimer::singleShot(0, this, [callback = std::move(callback)] {
            if (callback) {
                callback(QByteArray());
            }
        });
        return;
    }

    retrieve(QStringLiteral("files/") + fileId + QStringLiteral("/thumbnail"),
             std::move(callback));
}

void AttachmentService::retrieve(const QString& requestPath, Callback callback)
{
    if (!backend) {
        QTimer::singleShot(0, this, [callback = std::move(callback)] { if (callback) callback({}); });
        return;
    }
    auto pending = pendingCallbacks.find(requestPath);
    if (pending != pendingCallbacks.end()) {
        pending->push_back(std::move(callback));
        return;
    }

    pendingCallbacks.insert(
        requestPath, QVector<Callback> {std::move(callback)});

    NetworkRequest request(backend->networkSession(), requestPath, true);
    request.setPriority(QNetworkRequest::LowPriority);
    request.setAttribute(QNetworkRequest::BackgroundRequestAttribute, true);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::PreferCache);

    const QPointer<AttachmentService> guard(this);
    const auto generation = sessionGeneration;
    backend->httpTransport().get(request, HttpResponseCallback(
        [guard, generation, requestPath](QVariant, QByteArray data, const QNetworkReply& reply) {
            if (!guard || guard->sessionGeneration != generation) return;
            const int httpStatus = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply.error() != QNetworkReply::NoError || httpStatus < 200 || httpStatus >= 300) {
                data.clear();
            }
            const QVector<Callback> callbacks =
                guard->pendingCallbacks.take(requestPath);
            for (const Callback& current : callbacks) {
                if (current) {
                    current(data);
                }
            }
        }));
}

void AttachmentService::retrieveChecked(const QString& requestPath, DownloadCallback callback)
{
    if (!backend) {
        if (callback) callback({}, tr("Account is offline"));
        return;
    }
    NetworkRequest request(backend->networkSession(), requestPath, false);
    request.setPriority(QNetworkRequest::LowPriority);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    const QPointer<AttachmentService> guard(this);
    const auto generation = sessionGeneration;
    backend->httpTransport().get(request, HttpResponseCallback(
        [guard, generation, callback = std::move(callback), requestPath](QVariant, QByteArray data,
                                                       const QNetworkReply& reply) {
            if (!guard || guard->sessionGeneration != generation) return;
            const int httpStatus = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply.error() != QNetworkReply::NoError || httpStatus < 200 || httpStatus >= 300) {
                QString message = reply.errorString();
                const QJsonDocument json = QJsonDocument::fromJson(data);
                if (json.isObject()) {
                    const QJsonObject error = json.object();
                    const QString serverMessage = error.value(QStringLiteral("message")).toString();
                    const QString errorId = error.value(QStringLiteral("id")).toString();
                    if (!serverMessage.isEmpty()) message = serverMessage;
                    if (!errorId.isEmpty()) message += QStringLiteral(" (%1)").arg(errorId);
                }
                qWarning().noquote() << "ATTACHMENT_DOWNLOAD_FAILED"
                                     << requestPath << "HTTP" << httpStatus << message;
                if (callback) callback({}, QStringLiteral("HTTP %1: %2").arg(httpStatus).arg(message));
                return;
            }
            if (callback) callback(data, {});
        }));
}


QNetworkReply* AttachmentService::downloadToFile(
    const QString& fileId, const QString& path,
    ProgressCallback progress, CompletionCallback completed)
{
    if (fileId.isEmpty()) {
        if (completed) completed(tr("Missing file ID"));
        return nullptr;
    }

    if (!backend) {
        if (completed) completed(tr("Account is offline"));
        return nullptr;
    }

    auto output = QSharedPointer<QSaveFile>::create(path);
    if (!output->open(QIODevice::WriteOnly)) {
        if (completed) completed(output->errorString());
        return nullptr;
    }

    const QString requestPath = QStringLiteral("files/") + fileId;
    NetworkRequest request(backend->networkSession(), requestPath, false);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    QNetworkReply* reply = downloadManager.get(request);
    struct State {
        QByteArray serverError;
        QString writeError;
    };
    auto state = QSharedPointer<State>::create();

    const auto receive = [reply, output, state] {
        const QByteArray chunk = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status < 200 || status >= 300) {
            if (state->serverError.size() < 16384)
                state->serverError.append(chunk.left(16384 - state->serverError.size()));
            return;
        }
        if (state->writeError.isEmpty() && output->write(chunk) != chunk.size()) {
            state->writeError = output->errorString();
            reply->abort();
        }
    };
    connect(reply, &QIODevice::readyRead, this, receive);
    if (progress) {
        connect(reply, &QNetworkReply::downloadProgress, this,
                [progress](qint64 received, qint64 total) { progress(received, total); });
    }
    connect(reply, &QNetworkReply::finished, this,
            [reply, output, state, receive, completed = std::move(completed), requestPath] {
        receive();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString error = state->writeError;
        if (error.isEmpty() && (reply->error() != QNetworkReply::NoError
                                || status < 200 || status >= 300)) {
            error = reply->errorString();
            const QJsonDocument document = QJsonDocument::fromJson(state->serverError);
            if (document.isObject()) {
                const QJsonObject serverError = document.object();
                const QString message = serverError.value(QStringLiteral("message")).toString();
                const QString id = serverError.value(QStringLiteral("id")).toString();
                if (!message.isEmpty()) error = message;
                if (!id.isEmpty()) error += QStringLiteral(" (%1)").arg(id);
            }
            error = QStringLiteral("HTTP %1: %2").arg(status).arg(error);
        }
        if (error.isEmpty() && !output->commit()) {
            error = output->errorString();
        }
        if (!error.isEmpty()) {
            output->cancelWriting();
            qWarning().noquote() << "ATTACHMENT_DOWNLOAD_FAILED" << requestPath
                                 << "HTTP" << status << error;
        }
        reply->deleteLater();
        if (completed) completed(error);
    });
    return reply;
}

} // namespace Mattermost
