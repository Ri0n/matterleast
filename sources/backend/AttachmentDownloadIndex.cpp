// SPDX-License-Identifier: MIT
#include "AttachmentDownloadIndex.h"
#include "AccountIdentity.h"
#include "chat-area/post/attachments/AttachmentSavePaths.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QThread>
#include <QUuid>
#include <QVariant>
#include <limits>
#include <utility>

namespace Mattermost {
namespace {

QPointer<AttachmentDownloadIndex>& applicationIndex()
{
    static QPointer<AttachmentDownloadIndex> index;
    return index;
}

void destroyApplicationIndex()
{
    delete applicationIndex().data();
}

bool matches(const QFileInfo& file, qint64 size, qint64 modified)
{
    return file.isFile() && !file.isSymLink() && file.isReadable()
        && file.size() == size && file.lastModified().toMSecsSinceEpoch() == modified;
}
}

AttachmentDownloadIndex::AttachmentDownloadIndex(const QString& path, QObject* parent)
    : QObject(parent), databasePath(path),
      connectionName(QStringLiteral("attachment-downloads-") + QUuid::createUuid().toString())
{
}

AttachmentDownloadIndex::~AttachmentDownloadIndex()
{
    if (database.isValid()) {
        database.close();
        database = QSqlDatabase();
        QSqlDatabase::removeDatabase(connectionName);
    }
}

AttachmentDownloadIndex& AttachmentDownloadIndex::instance()
{
    auto& index = applicationIndex();
    if (!index) {
        const QDir root(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        index = new AttachmentDownloadIndex(root.filePath(QStringLiteral("downloads.sqlite3")),
                                            QCoreApplication::instance());
    }
    return *index;
}

QString AttachmentDownloadIndex::scope(const QString& server, const QString& user)
{
    const QString identity = accountIdentityKey(server, user);
    return identity.isEmpty() ? QString()
        : QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool AttachmentDownloadIndex::open()
{
    if (database.isOpen())
        return true;
    if (!QFileInfo(databasePath).dir().mkpath(QStringLiteral(".")))
        return false;
    if (!database.isValid()) {
        database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        // QObject children of QCoreApplication are normally destroyed after
        // its destructor has already retired Qt SQL (fatal on newer Qt).
        // Register after SQL initializes, so the singleton's live connection
        // is closed by the application post routines while Qt SQL still exists.
        if (database.isValid() && applicationIndex().data() == this)
            qAddPostRoutine(destroyApplicationIndex);
        database.setDatabaseName(databasePath);
        database.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=1000"));
    }
    if (!database.open())
        return false;
#ifndef Q_OS_WIN
    // Source identifiers and local filenames are personal metadata.
    QFile::setPermissions(databasePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("PRAGMA foreign_keys=ON"))
        || !query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS downloads ("
            "scope TEXT NOT NULL, file_id TEXT NOT NULL, name TEXT NOT NULL, "
            "path TEXT NOT NULL, size INTEGER NOT NULL, modified INTEGER NOT NULL, "
            "digest BLOB NOT NULL, managed INTEGER NOT NULL, saved INTEGER NOT NULL, "
            "PRIMARY KEY(scope, file_id, path))"))
        || !query.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS downloads_content ON downloads(scope, digest, name, size)"))
        || !query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS download_staging ("
            "path TEXT PRIMARY KEY NOT NULL, root TEXT NOT NULL)"))
        || !query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS download_publications ("
            "stage TEXT PRIMARY KEY NOT NULL REFERENCES download_staging(path) ON DELETE CASCADE, "
            "scope TEXT NOT NULL, file_id TEXT NOT NULL, name TEXT NOT NULL, "
            "path TEXT UNIQUE NOT NULL, size INTEGER NOT NULL, digest BLOB NOT NULL)"))
        || !query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS provider_downloads ("
            "scope TEXT NOT NULL, file_id TEXT NOT NULL, folder TEXT NOT NULL, "
            "uri TEXT NOT NULL, digest BLOB NOT NULL, size INTEGER NOT NULL, "
            "saved INTEGER NOT NULL, PRIMARY KEY(scope,file_id,folder,uri))"))) {
        database.close();
        return false;
    }
    // A lookup can precede the first reservation after a restart. Ordinary
    // readers need no writer lease when there is nothing to verify.
    if (query.exec(QStringLiteral("SELECT 1 FROM download_publications LIMIT 1")) && query.next()) {
        query.finish();
        QString error;
        ensureManagedWriter(error);
    }
    return true;
}

bool AttachmentDownloadIndex::forgetStaging(const QString& path)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral("DELETE FROM download_staging WHERE path=?"));
    query.addBindValue(path);
    return query.exec();
}

bool AttachmentDownloadIndex::recoverStaging()
{
    // Read the durable journal, never scan or infer ownership from a filename
    // in the user's download directory. The writer lease excludes live jobs.
    struct Entry {
        QString stage, root, scope, id, name, path;
        qint64 size;
        QByteArray digest;
        qint64 modified = 0;
        QByteArray actual;
    };
    QVector<Entry> entries;
    {
        QSqlQuery query(database);
        if (!query.exec(QStringLiteral(
                "SELECT s.path,s.root,p.scope,p.file_id,p.name,p.path,p.size,p.digest "
                "FROM download_staging s LEFT JOIN download_publications p ON p.stage=s.path")))
            return false;
        while (query.next()) {
            entries.append(Entry{query.value(0).toString(), query.value(1).toString(),
                                 query.value(2).toString(), query.value(3).toString(),
                                 query.value(4).toString(), query.value(5).toString(),
                                 query.value(6).toLongLong(), query.value(7).toByteArray(), 0, {}});
        }
    }
    auto pending = std::make_shared<QVector<Entry>>();
    const QRegularExpression stagingName(QStringLiteral("^\\.matterleast-part-[A-Za-z0-9]{6}$"));
    for (const auto& entry : entries) {
        const QFileInfo directory(entry.stage);
        const QFileInfo root(entry.root);
        // A changed or unavailable mount must not redirect recursive cleanup.
        // Keep the journal entry until the original directory is accessible.
        if (!root.isDir() || root.canonicalFilePath() != entry.root)
            continue;
        if (!directory.exists() && !directory.isSymLink()) {
            if (!forgetStaging(entry.stage))
                return false;
            continue;
        }
        if (!directory.isDir() || directory.isSymLink()
            || directory.absolutePath() != entry.root
            || directory.canonicalFilePath() != entry.stage
            || !stagingName.match(directory.fileName()).hasMatch())
            continue;
        // A remaining payload means rename never completed. Even identical
        // bytes at the target could then belong to another writer.
        const QFileInfo payload(QDir(entry.stage), QStringLiteral("payload"));
        const QFileInfo target(entry.path);
        if (!entry.path.isEmpty() && !payload.exists() && !payload.isSymLink()
            && target.absolutePath() == entry.root && target.isFile() && !target.isSymLink()
            && target.size() == entry.size && entry.digest.size() == 32) {
            pending->append(entry);
            continue;
        }
        if (!QDir(entry.stage).removeRecursively())
            return false;
        if (!forgetStaging(entry.stage))
            return false;
    }
    if (pending->isEmpty())
        return true;
    for (const auto& entry : std::as_const(*pending))
        recoveryWaiters.insert({entry.scope, entry.id}, {});
    // Hash interrupted publications serially off the UI thread. Only the
    // owner touches SQLite, and shutdown leaves unfinished work journaled.
    auto* worker = QThread::create([pending] {
        for (auto& entry : *pending) {
            const QFileInfo file(entry.path);
            entry.modified = file.lastModified().toMSecsSinceEpoch();
            QFile input(entry.path);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (file.dir().canonicalPath() != entry.root || !matches(file, entry.size, entry.modified)
                || !input.open(QIODevice::ReadOnly) || !hash.addData(&input))
                continue;
            entry.actual = hash.result();
        }
    });
    connect(worker, &QThread::finished, this, [this, pending] {
        for (const auto& entry : *pending) {
            const QFileInfo file(entry.path);
            if (entry.actual.isEmpty() || file.dir().canonicalPath() != entry.root
                || !matches(file, entry.size, entry.modified))
                continue;
            if (entry.actual == entry.digest) {
                // An explicit export made while the receipt was outstanding
                // must not be reclassified as a managed download.
                QSqlQuery exported(database);
                exported.prepare(QStringLiteral("SELECT 1 FROM downloads WHERE path=? AND managed=0 LIMIT 1"));
                exported.addBindValue(entry.path);
                if (!exported.exec())
                    continue;
                if (!exported.next() && !record(entry.scope, entry.id, entry.name, entry.path, entry.digest, true))
                    continue;
            }
            if (QDir().rmdir(entry.stage))
                forgetStaging(entry.stage);
        }
        auto waiters = std::move(recoveryWaiters);
        for (const auto& callbacks : std::as_const(waiters))
            for (const auto& ready : callbacks)
                ready();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    return true;
}

bool AttachmentDownloadIndex::awaitRecovery(const QString& scopeKey, const QString& fileId,
                                            std::function<void()> ready)
{
    auto it = recoveryWaiters.find({scopeKey, fileId});
    if (it == recoveryWaiters.end() || !ready)
        return false;
    it.value().append(std::move(ready));
    return true;
}

bool AttachmentDownloadIndex::ensureManagedWriter(QString& error)
{
    if (!open()) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot open the download index");
        return false;
    }
    if (!writerLock) {
        auto lock = std::make_unique<QLockFile>(databasePath + QStringLiteral(".managed.lock"));
        // A slow transfer must never be mistaken for an abandoned writer.
        // QLockFile can still recover a dead local process using its PID.
        lock->setStaleLockTime(0);
        if (!lock->tryLock(0)) {
            error = QCoreApplication::translate("AttachmentDownloadIndex", "Managed downloads are in use by another application instance");
            return false;
        }
        writerLock = std::move(lock);
    }
    if (!stagingRecovered) {
        if (!recoverStaging()) {
            error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot recover interrupted downloads");
            return false;
        }
        stagingRecovered = true;
    }
    return true;
}

QString AttachmentDownloadIndex::lookup(const QString& scopeKey, const QString& fileId,
                                        qint64 expectedSize, const QString& preferredPath)
{
    if (scopeKey.isEmpty() || fileId.isEmpty() || !open())
        return {};
    const auto preferred = preferredPath.isEmpty() ? QString() : QFileInfo(preferredPath).absoluteFilePath();
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT path,size,modified FROM downloads "
                                 "WHERE scope=? AND file_id=? ORDER BY saved DESC"));
    query.addBindValue(scopeKey);
    query.addBindValue(fileId);
    if (!query.exec())
        return {};
    QString fallback;
    while (query.next()) {
        const auto path = query.value(0).toString();
        const auto size = query.value(1).toLongLong();
        if ((expectedSize < 0 || size == expectedSize)
            && matches(QFileInfo(path), size, query.value(2).toLongLong())) {
            if (preferred.isEmpty() || preferred == path)
                return path;
            if (fallback.isEmpty())
                fallback = path;
        }
    }
    return fallback;
}

bool AttachmentDownloadIndex::record(const QString& scopeKey, const QString& fileId,
                                     const QString& name, const QString& path,
                                     const QByteArray& digest, bool managed)
{
    const QFileInfo info(path);
    if (scopeKey.isEmpty() || fileId.isEmpty() || !info.isFile()
        || info.isSymLink() || !info.isReadable() || !open())
        return false;
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO downloads(scope,file_id,name,path,size,modified,digest,managed,saved)"
        " VALUES(?,?,?,?,?,?,?,?,?)"));
    query.addBindValue(scopeKey);
    query.addBindValue(fileId);
    query.addBindValue(name);
    query.addBindValue(info.absoluteFilePath());
    query.addBindValue(info.size());
    query.addBindValue(info.lastModified().toMSecsSinceEpoch());
    query.addBindValue(digest.isNull() ? QByteArray("") : digest);
    query.addBindValue(managed ? 1 : 0);
    query.addBindValue(QDateTime::currentMSecsSinceEpoch());
    return query.exec();
}

bool AttachmentDownloadIndex::recordExport(const QString& scopeKey, const QString& fileId,
                                           const QString& path)
{
    // Do not downgrade a previously managed entry when it is re-registered
    // by a presentation consumer.
    if (lookup(scopeKey, fileId, -1, path) == QFileInfo(path).absoluteFilePath())
        return true;
    return record(scopeKey, fileId, QFileInfo(path).fileName(), path, {}, false);
}

QStringList AttachmentDownloadIndex::managedPaths(bool* ok)
{
    if (ok) *ok = false;
    if (!open())
        return {};
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("SELECT DISTINCT path FROM downloads WHERE managed=1 ORDER BY path")))
        return {};
    QStringList paths;
    while (query.next()) {
        const QFileInfo file(query.value(0).toString());
        if (file.isFile() && !file.isSymLink())
            paths.append(file.absoluteFilePath());
    }
    if (ok) *ok = true;
    return paths;
}

qint64 AttachmentDownloadIndex::managedBytes()
{
    bool ok = false;
    const auto paths = managedPaths(&ok);
    if (!ok)
        return -1;
    qint64 total = 0;
    for (const auto& path : paths) {
        const QFileInfo file(path);
        if (file.size() > std::numeric_limits<qint64>::max() - total)
            return -1;
        total += file.size();
    }
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral(
            "SELECT MAX(size) FROM provider_downloads GROUP BY uri UNION ALL "
            "SELECT size FROM download_publications p WHERE NOT EXISTS "
            "(SELECT 1 FROM downloads d WHERE d.path=p.path AND d.managed=1)")))
        return -1;
    while (query.next()) {
        const qint64 bytes = query.value(0).toLongLong();
        if (bytes < 0 || bytes > std::numeric_limits<qint64>::max() - total)
            return -1;
        total += bytes;
    }
    return total;
}

AttachmentDownloadIndex::Reservation::Reservation(const QString& root)
    : staging(QDir(root).filePath(QStringLiteral(".matterleast-part-XXXXXX")))
{
}

AttachmentDownloadIndex::Reservation::~Reservation()
{
    if (owner)
        owner->release(*this);
}

void AttachmentDownloadIndex::release(const Reservation& reservation)
{
    reservations.remove(reservation.destination.toCaseFolded());
    if (reservation.needsRecovery)
        return;
    // Only forget the journal after the private directory has been removed.
    // A failed removal remains recoverable on the next writer startup.
    const QString path = reservation.staging.path();
    const QFileInfo info(path);
    if (path.isEmpty())
        return;
    if (!info.exists() && !info.isSymLink()) {
        forgetStaging(path);
    } else if (info.isDir() && !info.isSymLink()
               && info.canonicalFilePath() == path
               && QDir(path).removeRecursively()) {
        forgetStaging(path);
    }
}

bool AttachmentDownloadIndex::canReserve(qint64 size, qint64 limit, QString& error)
{
    error.clear();
    if (!ensureManagedWriter(error))
        return false;
    qint64 used = managedBytes();
    if (used < 0) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot open the download index");
        return false;
    }
    if (size < 0 || limit < 0 || used > limit || size > limit - used) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Download storage limit reached. Free space or use Save as.");
        return false;
    }
    for (auto bytes : reservations) {
        if (bytes > limit - used) {
            error = QCoreApplication::translate("AttachmentDownloadIndex", "Download storage limit reached. Free space or use Save as.");
            return false;
        }
        used += bytes;
    }
    if (size > limit - used) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Download storage limit reached. Free space or use Save as.");
        return false;
    }
    return true;
}

QSharedPointer<AttachmentDownloadIndex::Reservation> AttachmentDownloadIndex::reserve(
    const QString& directory, const QString& name, qint64 size, qint64 limit, QString& error)
{
    if (!canReserve(size, limit, error))
        return {};
    if (directory.isEmpty() || !QDir().mkpath(directory)) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot create the download directory");
        return {};
    }
    const QString root = QFileInfo(directory).canonicalFilePath();
    if (root.isEmpty() || !QFileInfo(root).isDir()) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Invalid download directory");
        return {};
    }
    QSet<QString> names;
    // Full paths are case-folded for conservative cross-platform reservation.
    for (auto it = reservations.cbegin(); it != reservations.cend(); ++it) {
        if (QFileInfo(it.key()).absolutePath().toCaseFolded() == root.toCaseFolded())
            names.insert(QFileInfo(it.key()).fileName());
    }
    auto reservation = QSharedPointer<Reservation>(new Reservation(root));
    if (!reservation->staging.isValid()) {
        error = reservation->staging.errorString();
        return {};
    }
    reservation->destination = AttachmentSavePaths::unusedPath(QDir(root), name, names);
    reservation->size = size;
    QSqlQuery journal(database);
    journal.prepare(QStringLiteral("INSERT INTO download_staging(path,root) VALUES(?,?)"));
    journal.addBindValue(reservation->staging.path());
    journal.addBindValue(root);
    if (!journal.exec()) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot journal the download");
        return {};
    }
    // Cleanup now belongs to the journal owner, which checks that the
    // staging directory has not been redirected before removing it.
    reservation->staging.setAutoRemove(false);
    reservation->owner = this;
    reservations.insert(reservation->destination.toCaseFolded(), size);
    return reservation;
}

AttachmentDownloadIndex::ProviderReservation::~ProviderReservation()
{
    if (owner)
        owner->reservations.remove(key);
}

QSharedPointer<AttachmentDownloadIndex::ProviderReservation> AttachmentDownloadIndex::reserveProvider(
    const QString& scopeKey, const QString& fileId, const QString& folder,
    qint64 size, qint64 limit, QString& error)
{
    if (scopeKey.isEmpty() || fileId.isEmpty() || !folder.startsWith(QLatin1String("content://"))) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Invalid document provider destination");
        return {};
    }
    // No delimiter ambiguity: hash the length-independent serialized tuple.
    const auto identity = QJsonDocument(QJsonArray{scopeKey, fileId, folder}).toJson(QJsonDocument::Compact);
    const QString key = QStringLiteral("provider:")
        + QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
    if (reservations.contains(key)) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "This attachment is already being saved");
        return {};
    }
    if (!canReserve(size, limit, error))
        return {};
    auto reservation = QSharedPointer<ProviderReservation>::create();
    reservation->owner = this;
    reservation->key = key;
    reservation->size = size;
    reservations.insert(key, size);
    return reservation;
}

QVector<AttachmentDownloadIndex::ProviderDocument> AttachmentDownloadIndex::providerDocuments(
    const QString& scopeKey, const QString& fileId, const QString& folder, qint64 expectedSize)
{
    QVector<ProviderDocument> result;
    if (scopeKey.isEmpty() || fileId.isEmpty() || folder.isEmpty() || !open())
        return result;
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT uri,digest,size FROM provider_downloads "
                                 "WHERE scope=? AND file_id=? AND folder=? ORDER BY saved DESC"));
    query.addBindValue(scopeKey);
    query.addBindValue(fileId);
    query.addBindValue(folder);
    if (!query.exec())
        return result;
    while (query.next()) {
        const qint64 size = query.value(2).toLongLong();
        const QString uri = query.value(0).toString();
        const QByteArray digest = query.value(1).toByteArray();
        if (size >= 0 && (expectedSize < 0 || size == expectedSize)
            && digest.size() == 32 && uri.startsWith(QLatin1String("content://")))
            result.append({uri, digest, size});
    }
    return result;
}

bool AttachmentDownloadIndex::recordProvider(
    const QSharedPointer<ProviderReservation>& reservation,
    const QString& scopeKey, const QString& fileId, const QString& folder,
    const ProviderDocument& document)
{
    if (!reservation || reservation->owner != this || scopeKey.isEmpty() || fileId.isEmpty()
        || !folder.startsWith(QLatin1String("content://"))
        || !document.uri.startsWith(QLatin1String("content://"))
        || document.size != reservation->size || document.digest.size() != 32 || !open())
        return false;
    const auto identity = QJsonDocument(QJsonArray{scopeKey, fileId, folder}).toJson(QJsonDocument::Compact);
    const QString key = QStringLiteral("provider:")
        + QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
    if (reservation->key != key)
        return false;
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO provider_downloads(scope,file_id,folder,uri,digest,size,saved)"
        " VALUES(?,?,?,?,?,?,?)"));
    query.addBindValue(scopeKey);
    query.addBindValue(fileId);
    query.addBindValue(folder);
    query.addBindValue(document.uri);
    query.addBindValue(document.digest);
    query.addBindValue(document.size);
    query.addBindValue(qMax(QDateTime::currentMSecsSinceEpoch(), providerFence + 1));
    return query.exec();
}

QHash<QString, QHash<QString, qint64>> AttachmentDownloadIndex::providerSnapshots(bool& ok)
{
    ok = false;
    QHash<QString, QHash<QString, qint64>> result;
    QString error;
    if (!ensureManagedWriter(error))
        return result;
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("SELECT folder,uri,MAX(saved) FROM provider_downloads GROUP BY folder,uri")))
        return result;
    // The writer lease and this high-water mark protect replacement URIs
    // even if the clock moves backwards during the provider query.
    while (query.next()) {
        const qint64 saved = query.value(2).toLongLong();
        providerFence = qMax(providerFence, saved);
        result[query.value(0).toString()].insert(query.value(1).toString(), saved);
    }
    ok = true;
    return result;
}

bool AttachmentDownloadIndex::reconcileProvider(const QString& folder,
    const QHash<QString, qint64>& snapshot, const QSet<QString>& present, QString& error)
{
    if (folder.isEmpty() || !ensureManagedWriter(error))
        return false;
    if (!database.transaction()) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot update the download index");
        return false;
    }
    QSqlQuery query(database);
    query.prepare(QStringLiteral("DELETE FROM provider_downloads WHERE folder=? AND uri=? AND saved<=?"));
    for (auto it = snapshot.cbegin(); it != snapshot.cend(); ++it) {
        if (present.contains(it.key()))
            continue;
        query.bindValue(0, folder);
        query.bindValue(1, it.key());
        query.bindValue(2, it.value());
        if (!query.exec()) {
            database.rollback();
            error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot update the download index");
            return false;
        }
    }
    query.finish();
    if (!database.commit()) {
        database.rollback();
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot update the download index");
        return false;
    }
    return true;
}

QString AttachmentDownloadIndex::publish(const QSharedPointer<Reservation>& reservation,
                                          const QString& scopeKey, const QString& fileId,
                                          const QString& name, const QByteArray& digest, QString& error)
{
    error.clear();
    if (!reservation || reservation->owner != this || scopeKey.isEmpty()
        || fileId.isEmpty() || digest.size() != 32 || !open()) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot record the downloaded file");
        return {};
    }
    const QString staged = reservation->staging.filePath(QStringLiteral("payload"));
    const QFileInfo info(staged);
    if (!info.isFile() || info.isSymLink() || info.size() != reservation->size) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Downloaded file has an unexpected size");
        return {};
    }

    const QString safeName = AttachmentSavePaths::safeName(name);
    QString same;
    {
        QSqlQuery query(database);
        query.prepare(QStringLiteral("SELECT path,modified FROM downloads WHERE "
                                     "scope=? AND digest=? AND name=? AND size=? AND managed=1"));
        query.addBindValue(scopeKey);
        query.addBindValue(digest);
        query.addBindValue(safeName);
        query.addBindValue(info.size());
        if (!query.exec()) {
            error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot query the download index");
            return {};
        }
        while (query.next()) {
            const QString path = query.value(0).toString();
            const QFileInfo candidate(path);
            if (candidate.absolutePath() == QFileInfo(reservation->destination).absolutePath()
                && candidate.dir().canonicalPath() == candidate.absolutePath()
                && matches(candidate, info.size(), query.value(1).toLongLong())) {
                same = path;
                break;
            }
        }
    }
    if (!same.isEmpty()) {
        if (record(scopeKey, fileId, safeName, same, digest, true))
            return same;
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot record the downloaded file");
        return {};
    }

    // Persist the streaming digest before the file becomes visible. Removing
    // the staging journal also retires this receipt on normal completion.
    QSqlQuery receipt(database);
    receipt.prepare(QStringLiteral("INSERT INTO download_publications(stage,scope,file_id,name,path,size,digest)"
                                   " VALUES(?,?,?,?,?,?,?)"));
    receipt.addBindValue(reservation->staging.path());
    receipt.addBindValue(scopeKey);
    receipt.addBindValue(fileId);
    receipt.addBindValue(safeName);
    receipt.addBindValue(reservation->destination);
    receipt.addBindValue(info.size());
    receipt.addBindValue(digest);
    if (!receipt.exec()) {
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot journal the download");
        return {};
    }

    // QFile::rename refuses an existing destination, including an external
    // writer that created a file after our reservation. Never replace it.
    QFile payload(staged);
    const QFileInfo destination(reservation->destination);
    if (destination.exists() || destination.isSymLink()
        || destination.dir().canonicalPath() != destination.absolutePath()
        || !payload.rename(reservation->destination)) {
        receipt.prepare(QStringLiteral("DELETE FROM download_publications WHERE stage=?"));
        receipt.addBindValue(reservation->staging.path());
        receipt.exec();
        error = QCoreApplication::translate("AttachmentDownloadIndex", "Cannot publish the downloaded file without overwriting an existing file");
        return {};
    }
    if (!record(scopeKey, fileId, safeName, reservation->destination, digest, true)) {
        // Keep the completed user-visible file if index persistence fails.
        reservation->needsRecovery = true;
        error = QCoreApplication::translate("AttachmentDownloadIndex", "File saved, but the download index could not be updated");
        return {};
    }
    return reservation->destination;
}

} // namespace Mattermost
