// SPDX-License-Identifier: MIT
#include "ProfileLock.h"

#include "backend/AttachmentUploadService.h"
#include "options/StorageProfile.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace Mattermost {
namespace {

// The XDG base may be redirected. Neither of our two private path components
// may redirect cleanup to another profile.
bool validRoot(const QString& path)
{
    return QDir::isAbsolutePath(path) && !QDir(path).isRoot()
        && !QFileInfo(path).isSymLink() && !QFileInfo(QFileInfo(path).absolutePath()).isSymLink();
}

} // namespace

ProfileLock::Result ProfileLock::acquire()
{
    if (lock || !StorageProfile::current().isolated())
        return Result::StorageError;

    const auto local = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (!validRoot(local) || !validRoot(data) || !validRoot(cache)
        || QFileInfo(QDir(cache).filePath(QStringLiteral("post-cache"))).isSymLink()
        || !QDir().mkpath(local))
        return Result::StorageError;

    const auto path = QDir(local).filePath(QStringLiteral("instance.lock"));
    if (QFileInfo(path).isSymLink())
        return Result::StorageError;
    lock.emplace(path);
    // A live SSH or tmux session can own this profile indefinitely.
    lock->setStaleLockTime(0);
    if (!lock->tryLock(100))
        return lock->error() == QLockFile::LockFailedError ? Result::Busy : Result::StorageError;

    if (!QDir().mkpath(data) || !QDir().mkpath(cache))
        return Result::StorageError;
    AttachmentUploadService::pruneOrphanedLocalFiles(
        data, local, QDateTime::currentDateTimeUtc().addDays(-7));
    return Result::Acquired;
}

} // namespace Mattermost
