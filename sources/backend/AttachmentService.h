#pragma once

#include <functional>
#include <memory>

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QCache>
#include <QSet>
#include <QFileSystemWatcher>
#include <QObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QVector>

#include "HTTPConnector.h"

namespace Mattermost {

class Backend;
class PostCacheService;
class AttachmentService : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const QByteArray&)>;
    using DownloadCallback = std::function<void(const QByteArray&, const QString&)>;

    explicit AttachmentService(QObject* parent = nullptr);
    ~AttachmentService() override;
    void setBackend(Backend* session);
    void setCacheContext(PostCacheService& cache, const QString& server, const QString& userId);
    void detachBackend(Backend& session);
    bool online() const { return !backend.isNull(); }
    quint64 dataGeneration() const { return accountGeneration; }
    // Logout invalidates account-owned saved-file references as well as requests.
    void clearSessionState();

    void retrieveFile(const QString& fileId, Callback callback);
    void downloadFile(const QString& fileId, DownloadCallback callback);
    using ProgressCallback = std::function<void(qint64, qint64)>;
    using CompletionCallback = std::function<void(const QString&)>;
    // Streams successful responses to an atomic destination file. The reply
    // may be aborted by the caller; destruction belongs to this service.
    QNetworkReply* downloadToFile(const QString& fileId, const QString& path,
                                  ProgressCallback progress, CompletionCallback completed);
    // A successfully saved attachment is reusable across virtualized message widgets.
    // Only user-owned destinations are recorded; missing/modified files are
    // rejected at lookup, and entries are scoped to this account.
    void rememberLocalFile(const QString& fileId, const QString& path);
    // preferredPath is used when a media decoder reopens an earlier saved
    // location after another copy of the same attachment was saved.
    QString localFilePath(const QString& fileId, qint64 expectedSize = -1,
                          const QString& preferredPath = {});
    // Lightweight account-scoped metadata; no decoder or file ownership.
    Q_INVOKABLE qint64 mediaDuration(const QString& fileId) const;
    Q_INVOKABLE void requestMediaMetadata(const QString& fileId);
    void rememberMediaDuration(const QString& fileId, qint64 duration);
    // Managed original cache shared by the two frontends. The returned
    // lease must be retained through download, decoding and export.
    using MediaFileLease = std::shared_ptr<const QString>;
    QString mediaCachePath(const QString& fileId, const QString& fileName) const;
    Q_INVOKABLE bool mediaCached(const QString& fileId, const QString& fileName, qint64 expectedSize) const;
    MediaFileLease leaseMediaFile(const QString& path) const;
    bool rememberCachedMedia(const QString& fileId, const QString& fileName,
                             const QString& path, qint64 expectedSize);
    void retrievePreview(const QString& fileId, Callback callback);
    void retrieveThumbnail(const QString& fileId, Callback callback);

signals:
    void sessionChanged();
    void accountDataCleared();
    void mediaDurationChanged(const QString& fileId);
    void mediaAvailabilityChanged(const QString& fileId);

private:
    void cancelRequests();
    void retrieve(const QString& requestPath, Callback callback);
    void retrieveChecked(const QString& requestPath, DownloadCallback callback);

    QPointer<Backend> backend;
    QMetaObject::Connection sessionEndingConnection;
    quint64 sessionGeneration = 0;
    quint64 accountGeneration = 0;
    QNetworkAccessManager downloadManager;
    struct LocalFile {
        QString path;
        qint64 size = 0;
        QDateTime modified;
    };
    QHash<QString, QVector<LocalFile>> localFiles;
    // Disposable, bounded RAM projection of the durable attachment rows.
    QCache<QString, qint64> mediaDurations{4096};
    PostCacheService* postCache = nullptr;
    QString cacheServer;
    QString cacheUserId;
    QString cacheDirectory;
    QFileSystemWatcher cacheWatcher;
    QSet<QString> pendingMetadata;
    bool metadataReadScheduled = false;
    void loadPendingMetadata();
    QHash<QString, QVector<Callback>> pendingCallbacks;
};

} // namespace Mattermost
