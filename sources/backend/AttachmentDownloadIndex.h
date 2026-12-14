// SPDX-License-Identifier: MIT
#pragma once

#include <memory>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSharedPointer>
#include <QSqlDatabase>
#include <QStringList>
#include <QSet>
#include <QTemporaryDir>
#include <QVector>

class QLockFile;

namespace Mattermost {

// Application-wide accounting, separate from the evictable message/HTTP caches.
// Used on the owning application thread. Reservations include all live accounts.
class AttachmentDownloadIndex final : public QObject
{
public:
    explicit AttachmentDownloadIndex(const QString& databasePath, QObject* parent = nullptr);
    ~AttachmentDownloadIndex() override;
    static AttachmentDownloadIndex& instance();
    static QString scope(const QString& server, const QString& user);

    struct Reservation {
        ~Reservation();
        QString destination;
        QTemporaryDir staging;
        qint64 size = 0;
    private:
        friend class AttachmentDownloadIndex;
        explicit Reservation(const QString& root);
        QPointer<AttachmentDownloadIndex> owner;
    };
    QString lookup(const QString& scopeKey, const QString& fileId, qint64 expectedSize,
                   const QString& preferredPath = {});
    // Explicit exports are indexed but never subject to managed storage limits.
    bool recordExport(const QString& scopeKey, const QString& fileId, const QString& path);
    QSharedPointer<Reservation> reserve(const QString& directory, const QString& name,
                                        qint64 size, qint64 limit, QString& error);
    // Publish a complete, size-checked staging file without overwriting anything.
    // Identical bytes with the same original name within one account may share a path.
    QString publish(const QSharedPointer<Reservation>& reservation, const QString& scopeKey,
                    const QString& fileId, const QString& name, const QByteArray& digest,
                    QString& error);
    // Provider documents have no trustworthy QFileInfo identity. Their URI
    // and content hash are verified by the platform adapter before reuse.
    struct ProviderDocument {
        QString uri;
        QByteArray digest;
        qint64 size = 0;
    };
    struct ProviderReservation {
        ~ProviderReservation();
    private:
        friend class AttachmentDownloadIndex;
        QPointer<AttachmentDownloadIndex> owner;
        QString key;
        qint64 size = 0;
    };
    QSharedPointer<ProviderReservation> reserveProvider(
        const QString& scopeKey, const QString& fileId, const QString& folder,
        qint64 size, qint64 limit, QString& error);
    QVector<ProviderDocument> providerDocuments(const QString& scopeKey, const QString& fileId,
                                               const QString& folder, qint64 expectedSize);
    bool recordProvider(const QSharedPointer<ProviderReservation>& reservation,
                        const QString& scopeKey, const QString& fileId, const QString& folder,
                        const ProviderDocument& document);
    // A successful complete listing of the selected tree may retire missing
    // records; a failed or partial listing must not change accounting.
    QHash<QString, qint64> providerSnapshot(const QString& folder, bool& ok);
    bool reconcileProvider(const QString& folder, const QHash<QString, qint64>& snapshot,
                           const QSet<QString>& present, QString& error);
    qint64 managedBytes();
    QStringList managedPaths(bool* ok = nullptr);

private:
    bool open();
    bool ensureManagedWriter(QString& error);
    bool canReserve(qint64 size, qint64 limit, QString& error);
    bool recoverStaging();
    bool forgetStaging(const QString& path);
    bool record(const QString& scopeKey, const QString& fileId, const QString& name,
                const QString& path, const QByteArray& digest, bool managed);
    void release(const Reservation& reservation);
    QString databasePath;
    QString connectionName;
    QSqlDatabase database;
    QHash<QString, qint64> reservations;
    std::unique_ptr<QLockFile> writerLock;
    bool stagingRecovered = false;
};
}
