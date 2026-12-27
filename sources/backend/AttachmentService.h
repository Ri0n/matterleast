#pragma once

#include <functional>

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QCache>
#include <QUrl>
#include <QStringList>
#include <QJsonObject>
#include <QObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QSharedPointer>
#include <QVector>
#include <QVariantMap>

#include "HTTPConnector.h"

class QCryptographicHash;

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
    void detachBackend(Backend& session);
    bool online() const { return !backend.isNull(); }
    quint64 dataGeneration() const { return accountGeneration; }
    // Logout invalidates account-owned saved-file references as well as requests.
    void clearSessionState();

    void retrieveFile(const QString& fileId, Callback callback);
    // Full original in the account's HTTP cache; previews/thumbnails do not qualify.
    QUrl originalFileUrl(const QString& fileId) const;
    bool hasCachedOriginal(const QString& fileId) const;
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
    // Opaque index scope for platform document-provider adapters. Empty
    // until a remote identity has been verified for this account.
    QString downloadScope() const;
    using ManagedCompletion = std::function<void(const QString& path, const QString& error)>;
    QNetworkReply* downloadManagedFile(const QString& fileId, const QString& name,
                                       qint64 expectedSize, const QString& directory,
                                       ProgressCallback progress, ManagedCompletion completed);
    static bool isLocalOnlyFileId(const QString& fileId)
    { return fileId.startsWith(QLatin1String("local-pending-")); }
    // preferredPath is used when a media decoder reopens an earlier saved
    // location after another copy of the same attachment was saved.
    QString localFilePath(const QString& fileId, qint64 expectedSize = -1,
                          const QString& preferredPath = {});
    // Account binds the existing repository cache to a verified remote identity.
    // The repository outlives this service.
    void setCacheScope(PostCacheService& cache, const QString& server, const QString& userId);
    // JSON-compatible fields; missing/null means unknown, not an erasure.
    Q_INVOKABLE void requestMediaMetadata(const QString& fileId);
    void updateMediaMetadata(const QString& fileId, const QVariantMap& changes);
    void retrievePreview(const QString& fileId, Callback callback);
    void retrieveThumbnail(const QString& fileId, Callback callback);
    void retrieveExternalImage(const QUrl& source, Callback callback);

signals:
    void sessionChanged();
    void accountDataCleared();
    // Emitted only after a valid user-owned destination has been recorded.
    void localFileSaved(const QString& fileId);
    void mediaMetadataChanged(const QString& fileId, const QVariantMap& fields);
    void externalImagePolicyChanged();

private:
    struct ManagedTransfer;
    QHash<QString, QSharedPointer<ManagedTransfer>> managedTransfers;
    QNetworkReply* streamToFile(const QString& fileId, const QString& path,
                               ProgressCallback progress, CompletionCallback completed,
                               qint64 expectedSize, const QSharedPointer<QCryptographicHash>& hash);
    void cancelRequests();
    void cancelExternalImages();
    void refreshExternalImagePolicy();
    void retrieve(const QString& requestPath, Callback callback);
    void retrieveChecked(const QString& requestPath, DownloadCallback callback);

    QPointer<Backend> backend;
    QMetaObject::Connection sessionEndingConnection;
    QMetaObject::Connection imageProxyModeConnection;
    quint64 sessionGeneration = 0;
    quint64 accountGeneration = 0;
    QNetworkAccessManager downloadManager;
    QNetworkAccessManager externalImageManager;
    struct LocalFile {
        QString path;
        qint64 size = 0;
        QDateTime modified;
    };
    QHash<QString, QVector<LocalFile>> localFiles;
    PostCacheService* cacheService = nullptr;
    QString cacheServer;
    QString cacheUserId;
    quint64 metadataReadSequence = 0;
    struct PendingMetadataRead {
        quint64 sequence;
        QJsonObject newerFields;
    };
    QHash<QString, PendingMetadataRead> pendingMetadataReads;
    QHash<QString, QVector<Callback>> pendingCallbacks;
    QHash<QString, QVector<Callback>> pendingExternalImages;
    QList<QPointer<QNetworkReply>> externalImageReplies;
    quint64 externalImageGeneration = 0;
    QCache<QString, QByteArray> externalImageCache{16 * 1024};
};

} // namespace Mattermost
