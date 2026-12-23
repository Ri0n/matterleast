#pragma once

#include <functional>
#include <memory>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

namespace Mattermost {

class Backend;
class BackendChannel;
class ResumableUpload;

// Immutable snapshot for provider workers; zero means no advertised size limit.
struct AttachmentUploadLimits
{
    qint64 maxBytes = 0;
    bool enabled = true;
    QString error(qint64 bytes) const;
};

// Immutable input identity shared by the editor and the durable outbox.
struct PendingAttachment
{
    QString uploadId;
    QString path;
    QString fileId;
};

enum class AttachmentUploadState {
    Uploading,
    Ready,
    Failed,
};

struct AttachmentUpload
{
    QString id;
    QString channelId;
    QString path;
    QString fileId;
    QString error;
    qint64 bytesSent = 0;
    qint64 bytesTotal = 0;
    int progressPercent = -1;
    qint64 sourceSize = -1;
    QDateTime sourceModified;
    AttachmentUploadState state = AttachmentUploadState::Uploading;
    quint64 generation = 0;
    int batchHolds = 0;
    bool releasePending = false;
    std::shared_ptr<ResumableUpload> transfer;
};

/**
 * Backend-scoped owner for attachment uploads.
 *
 * Composer widgets may stage files before Send for latency hiding, but the
 * upload lifetime is not tied to the composer. PendingPostService can retain
 * the same upload ID after the composer has handed the outgoing operation to
 * the outbox.
 */
class AttachmentUploadService final : public QObject
{
    Q_OBJECT
public:
    static AttachmentUploadService& instance(Backend& backend);

    // App-generated local files have a durable location, independent of
    // the lifetime of a particular editor or transport.
    static QString newClipboardFilePath();
    // Store oversized pasted text in the same durable attachment store as
    // imported documents. Empty result means no file was admitted.
    static QString storePastedText(const QString& text, QString& error,
                                   AttachmentUploadLimits limits = {});
    // Copy a picker-provided local file (including Qt's Android content
    // file engine) to an app-owned path, preserving the visible filename.
    // May block on provider I/O; call off the GUI thread.
    static QString importLocalFile(const QString& source, QString& error,
                                   const std::function<bool()>& keepGoing = {},
                                   AttachmentUploadLimits limits = {},
                                   const std::function<void(qint64)>& progress = {});
    static bool isManagedLocalFile(const QString& path);
    static void removeManagedLocalFile(const QString& path);
    // Call once under the single-instance lock, before opening accounts.
    // Abort cleanup if any durable draft/outbox store cannot be inspected.
    static int pruneOrphanedLocalFiles(const QString& dataRoot, const QString& localRoot,
                                       const QDateTime& olderThan);

    QString stage(BackendChannel& channel,
                  const QString& path,
                  const QString& uploadId = QString());
    const AttachmentUpload* upload(const QString& uploadId) const;
    bool retry(const QString& uploadId);
    void release(const QString& uploadId);

    // Resolve an edit's staged files in their original order, reusing ready
    // IDs and retrying failed uploads through the same service. The observer
    // is independent of the upload lifetime and cancelled with receiver/session.
    using BatchCallback = std::function<void(QList<PendingAttachment>, QString)>;
    void resolveBatch(BackendChannel& channel, QList<PendingAttachment> attachments,
                      QObject& receiver, BatchCallback callback);

signals:
    void changed(const QString& uploadId);
    void progressChanged(const QString& uploadId);

private:
    friend class Backend;
    void clear() { uploads.clear(); }
    explicit AttachmentUploadService(Backend& backend);
    void start(const QString& uploadId);
    void startResumable(AttachmentUpload& upload,
                        std::function<void(QString, QString)> finish,
                        std::function<void(qint64, qint64)> progress);

    Backend& backend;
    QHash<QString, AttachmentUpload> uploads;
    quint64 nextGeneration = 0;
};

} // namespace Mattermost
