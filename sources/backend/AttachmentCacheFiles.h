#pragma once

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>

#include <memory>

namespace Mattermost::AttachmentCacheFiles {

// The path is derived from verified account identity and immutable file ID,
// never from an attachment's untrusted filename or a user destination.
inline QString directory(const QString& databasePath)
{
    return QFileInfo(databasePath).absoluteDir().filePath(QStringLiteral("attachment-files-v1"));
}

inline QString prefix(QString server, const QString& userId, const QString& fileId)
{
    server = server.trimmed();
    while (server.endsWith(QLatin1Char('/')))
        server.chop(1);
    const auto key = server.toUtf8() + '\0' + userId.trimmed().toUtf8() + '\0' + fileId.toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex());
}

inline bool managedName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-f0-9]{64}\\.cache\\.[a-z0-9]{1,10}$"));
    return pattern.match(name).hasMatch();
}

inline QString path(const QString& directory, const QString& server, const QString& userId,
                    const QString& fileId, const QString& fileName)
{
    if (directory.isEmpty() || server.isEmpty() || userId.isEmpty() || fileId.isEmpty())
        return {};
    QString suffix = QFileInfo(fileName).suffix().toLower();
    static const QRegularExpression safeSuffix(QStringLiteral("^[a-z0-9]{1,10}$"));
    if (!safeSuffix.match(suffix).hasMatch())
        suffix = QStringLiteral("bin");
    return QDir(directory).filePath(prefix(server, userId, fileId) + QStringLiteral(".cache.") + suffix);
}

inline bool prepareDirectory(const QString& path)
{
    const auto dir = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(dir) || QFileInfo(dir).isSymLink())
        return false;
#ifdef Q_OS_UNIX
    // Persistent originals are readable by the local application user only.
    if (!QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
        return false;
#endif
    return true;
}

inline bool valid(const QString& path, qint64 expectedSize = -1)
{
    if (path.isEmpty())
        return false;
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink() && file.isReadable()
        && (expectedSize < 0 || file.size() == expectedSize);
}

// A lease pins the complete file (or its future atomic destination) across
// decoder/export lifetime. The worker can prune files of any account without
// removing a path which is currently being read or downloaded.
using Lease = std::shared_ptr<const QString>;

struct Pins {
    QMutex mutex;
    QHash<QString, int> counts;
};

inline Pins& pins()
{
    static Pins value;
    return value;
}

inline Lease pin(const QString& path)
{
    if (path.isEmpty())
        return {};
    {
        auto& state = pins();
        QMutexLocker locker(&state.mutex);
        ++state.counts[path];
    }
    return Lease(new QString(path), [](const QString* value) {
        auto& state = pins();
        {
            QMutexLocker locker(&state.mutex);
            auto it = state.counts.find(*value);
            if (it != state.counts.end() && --it.value() == 0)
                state.counts.erase(it);
        }
        delete value;
    });
}

inline void touch(const QString& path)
{
    QFile file(path);
    if (file.open(QIODevice::ReadOnly))
        file.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
}

inline void prune(const QString& directory, qint64 maxBytes)
{
    // Serialize filesystem maintenance across the existing account workers.
    // The UI only takes the smaller pin lock, not the directory-scan lock.
    static QMutex maintenance;
    QMutexLocker maintenanceLock(&maintenance);
    QDir dir(directory);
    if (!dir.exists() || QFileInfo(directory).isSymLink())
        return;
    const auto files = dir.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Time | QDir::Reversed);
    qint64 bytes = 0;
    for (const auto& file : files) {
        if (managedName(file.fileName()))
            bytes += file.size();
    }
    for (const auto& file : files) {
        if (bytes <= maxBytes)
            break;
        if (!managedName(file.fileName()))
            continue;
        const auto path = file.absoluteFilePath();
        auto& state = pins();
        QMutexLocker locker(&state.mutex);
        if (!state.counts.contains(path)
            && (!QFileInfo::exists(path) || QFile::remove(path)))
            bytes -= file.size();
    }
}

} // namespace Mattermost::AttachmentCacheFiles
