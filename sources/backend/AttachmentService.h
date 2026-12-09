#pragma once

#include <functional>

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QStringList>
#include <QJsonObject>
#include <QObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QVector>
#include <QVariantMap>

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
    // Account binds the existing repository cache to a verified remote identity.
    // The repository outlives this service.
    void setCacheScope(PostCacheService& cache, const QString& server, const QString& userId);
    // JSON-compatible fields; missing/null means unknown, not an erasure.
    Q_INVOKABLE void requestMediaMetadata(const QString& fileId);
    void updateMediaMetadata(const QString& fileId, const QVariantMap& changes);
    // Explicit choices survive virtualized delegates and transport replacement.
    // The global default is supplied by the presentation, not the network layer.
    Q_INVOKABLE bool imagePreviewsVisible(const QString& postId, bool defaultVisible) const;
    Q_INVOKABLE void setImagePreviewsVisible(const QString& postId, bool visible);
    void retrievePreview(const QString& fileId, Callback callback);
    void retrieveThumbnail(const QString& fileId, Callback callback);

signals:
    void sessionChanged();
    void accountDataCleared();
    void imagePreviewVisibilityChanged(const QString& postId);
    void mediaMetadataChanged(const QString& fileId, const QVariantMap& fields);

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
    QHash<QString, bool> imagePreviewOverrides;
    QStringList imagePreviewOverrideOrder;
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
};

} // namespace Mattermost
