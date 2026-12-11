#include "AttachmentService.h"

#include <utility>

#include <QFileInfo>
#include <QFile>
#include <QCoreApplication>
#include <QThreadPool>
#include <QRunnable>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSharedPointer>
#include <QPointer>
#include <QTimer>

#include "Backend.h"
#include "PostCacheService.h"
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

void AttachmentService::clearSessionState()
{
    setBackend(nullptr);
    ++accountGeneration;
    localFiles.clear();
    pendingMetadataReads.clear();
    cacheService = nullptr;
    cacheServer.clear();
    cacheUserId.clear();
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

void AttachmentService::setCacheScope(PostCacheService& cache, const QString& server,
                                      const QString& userId)
{
    if (cacheService == &cache && cacheServer == server && cacheUserId == userId)
        return;
    if (cacheService)
        clearSessionState();
    cacheService = &cache;
    cacheServer = server;
    cacheUserId = userId;
}

void AttachmentService::requestMediaMetadata(const QString& fileId)
{
    if (!cacheService || fileId.isEmpty() || isLocalOnlyFileId(fileId)
        || pendingMetadataReads.contains(fileId))
        return;
    const auto sequence = ++metadataReadSequence;
    pendingMetadataReads.insert(fileId, {sequence, {}});
    const QPointer<AttachmentService> guard(this);
    cacheService->loadAttachmentMetadata(cacheServer, cacheUserId, fileId,
        [guard, fileId, sequence](QJsonObject metadata) {
            if (!guard)
                return;
            const auto pending = guard->pendingMetadataReads.find(fileId);
            if (pending == guard->pendingMetadataReads.end() || pending->sequence != sequence)
                return;
            const auto newer = std::move(pending->newerFields);
            guard->pendingMetadataReads.erase(pending);
            for (auto it = newer.constBegin(); it != newer.constEnd(); ++it)
                metadata.insert(it.key(), it.value());
            if (!metadata.isEmpty())
                emit guard->mediaMetadataChanged(fileId, metadata.toVariantMap());
        });
}

void AttachmentService::updateMediaMetadata(const QString& fileId, const QVariantMap& changes)
{
    if (fileId.isEmpty() || changes.isEmpty())
        return;
    auto fields = QJsonObject::fromVariantMap(changes);
    for (auto it = fields.begin(); it != fields.end();) {
        const bool dimension = it.key() == QLatin1String("videoWidth")
            || it.key() == QLatin1String("videoHeight");
        const QJsonValue value = it.value();
        if (value.isNull() || value.isUndefined()
            || ((dimension || it.key() == QLatin1String("durationMs")) && value.toDouble() <= 0))
            it = fields.erase(it);
        else
            ++it;
    }
    if (fields.isEmpty())
        return;
    // Overlay observations made after a pending read was queued. This
    // preserves unrelated cached fields without a second disk read.
    auto pending = pendingMetadataReads.find(fileId);
    if (pending != pendingMetadataReads.end()) {
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it)
            pending->newerFields.insert(it.key(), it.value());
    }
    if (cacheService && !isLocalOnlyFileId(fileId))
        cacheService->updateAttachmentMetadata(cacheServer, cacheUserId, fileId, fields);
    emit mediaMetadataChanged(fileId, fields.toVariantMap());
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
    emit localFileSaved(fileId);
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

bool AttachmentService::hasCachedOriginal(const QString& fileId) const
{
    if (!backend || fileId.isEmpty() || isLocalOnlyFileId(fileId)) return false;
    const NetworkRequest request(backend->networkSession(), QStringLiteral("files/") + fileId, true);
    return backend->httpTransport().hasCompleteCachedResponse(request.url());
}

void AttachmentService::retrieveFile(const QString& fileId, Callback callback)
{
    const auto local = localFilePath(fileId);
    if (!local.isEmpty()) {
        const QPointer<AttachmentService> guard(this);
        const auto generation = dataGeneration();
        QThreadPool::globalInstance()->start(QRunnable::create(
            [local, guard, generation, callback = std::move(callback)]() mutable {
                QFile file(local);
                auto data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
                if (auto* app = QCoreApplication::instance())
                    QMetaObject::invokeMethod(app, [guard, generation, data = std::move(data),
                                                   callback = std::move(callback)]() {
                        if (guard && guard->dataGeneration() == generation && callback)
                            callback(data);
                    }, Qt::QueuedConnection);
            }));
        return;
    }
    if (fileId.isEmpty() || isLocalOnlyFileId(fileId)) {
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
    if (fileId.isEmpty() || isLocalOnlyFileId(fileId)) {
        if (callback) callback({}, tr("Missing file ID"));
        return;
    }
    retrieveChecked(QStringLiteral("files/") + fileId, std::move(callback));
}

void AttachmentService::retrievePreview(const QString& fileId, Callback callback)
{
    if (fileId.isEmpty() || isLocalOnlyFileId(fileId)) {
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
    if (fileId.isEmpty() || isLocalOnlyFileId(fileId)) {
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
    if (fileId.isEmpty() || isLocalOnlyFileId(fileId)) {
        if (completed) completed(tr("Remote file is not available"));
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
