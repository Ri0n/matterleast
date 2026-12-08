// SPDX-License-Identifier: MIT
#include "MobileFileSource.h"
#include "backend/AttachmentCacheFiles.h"
#include "chat-area/post/attachments/AttachmentSavePaths.h"
#ifdef Q_OS_ANDROID
#include "AndroidDownloadFolder.h"
#include "options/MLOptions.h"
#include "Settings.h"
#endif

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

namespace Mattermost {
MobileFileSource::~MobileFileSource()
{
    ++_generation;
    if (_reply)
        _reply->abort();
}
void MobileFileSource::setService(QObject* value)
{
    auto* next = qobject_cast<AttachmentService*>(value);
    if (_service == next)
        return;
    if (_service)
        disconnect(_service.data(), nullptr, this, nullptr);
    _service = next;
    if (next) {
        connect(next, &AttachmentService::sessionChanged, this, [this] { reset(); schedule(); });
        connect(next, &AttachmentService::accountDataCleared, this, [this] { reset(); });
        connect(next, &QObject::destroyed, this, [this] {
            _service.clear();
            reset();
            emit serviceChanged();
        });
    }
    reset();
    schedule();
    emit serviceChanged();
}
void MobileFileSource::setFileId(const QString& id)
{
    if (_id == id)
        return;
    _id = id;
    reset();
    schedule();
    emit fileChanged();
}
void MobileFileSource::setFileName(const QString& name)
{
    if (_name == name)
        return;
    _name = name;
    emit fileChanged();
}
void MobileFileSource::setFileSize(qint64 size)
{
    if (_size == size)
        return;
    _size = size;
    emit fileChanged();
}
void MobileFileSource::rememberDuration(const QUrl& source, qint64 duration)
{
    if (_service && !_source.isEmpty() && source == _source)
        _service->rememberMediaDuration(_id, duration);
}

void MobileFileSource::retry()
{
    if (_saving)
        return;
    reset();
    schedule();
}
void MobileFileSource::reset()
{
    ++_generation;
    auto reply = _reply;
    _reply.clear();
    if (reply)
        reply->abort();
    _source = QUrl();
    _directory.reset();
    _fileLease.reset();
    _loading = false;
    _saving = false;
    _progress = 0;
    _error.clear();
    emit changed();
}
void MobileFileSource::schedule()
{
    if (_scheduled)
        return;
    _scheduled = true;
    QTimer::singleShot(0, this, [this] {
        _scheduled = false;
        if (_id.isEmpty() || _loading || !_source.isEmpty() || !_service)
            return;
        const QString cached = _service->localFilePath(_id, _size > 0 ? _size : -1);
        if (!cached.isEmpty()) {
            _source = QUrl::fromLocalFile(cached);
            _progress = 1;
            emit changed();
            return;
        }
        QString path = _service->mediaCachePath(_id, _name);
        const auto expectedSize = _size > 0 ? _size : -1;
        auto lease = _service->leaseMediaFile(path);
        if (lease && AttachmentCacheFiles::valid(path, expectedSize)) {
            _fileLease = lease;
            if (!_service->rememberCachedMedia(_id, _name, path, expectedSize)) {
                _fileLease.reset();
                _error = tr("Attachment cache validation failed");
                emit changed();
                return;
            }
            _source = QUrl::fromLocalFile(path);
            _progress = 1;
            emit changed();
            return;
        }
        if (!_service->online()) {
            _error = tr("Attachment unavailable offline");
            emit changed();
            return;
        }
        // If the verified account cache cannot be used, preserve the old
        // private temporary-file behavior rather than preventing playback.
        std::shared_ptr<QTemporaryDir> directory;
        if (!lease) {
            directory = std::make_shared<QTemporaryDir>();
            if (!directory->isValid()) {
                _error = tr("Cannot create private attachment storage");
                emit changed();
                return;
            }
            path = directory->filePath(AttachmentSavePaths::safeName(_name));
        }
        _directory = directory;
        _fileLease = lease;
        const auto generation = ++_generation;
        _loading = true;
        emit changed();
        const QPointer<MobileFileSource> self(this);
        _reply = _service->downloadToFile(_id, path,
            [self, generation](qint64 received, qint64 total) {
                if (self && self->_generation == generation) {
                    self->_progress = total > 0 ? qBound<qreal>(0, qreal(received) / total, 1) : 0;
                    emit self->changed();
                }
            }, [self, generation, path, directory, lease, expectedSize](const QString& error) {
                if (!self || self->_generation != generation)
                    return;
                self->_reply.clear();
                self->_loading = false;
                self->_error = error;
                if (error.isEmpty()) {
                    const bool valid = lease
                        ? self->_service && self->_service->rememberCachedMedia(
                            self->_id, self->_name, path, expectedSize)
                        : AttachmentCacheFiles::valid(path, expectedSize);
                    if (!self || self->_generation != generation)
                        return;
                    if (valid) {
                        self->_source = QUrl::fromLocalFile(path);
                        self->_progress = 1;
                    } else {
                        self->_error = tr("Attachment size or cache validation failed");
                    }
                }
                emit self->changed();
            });
    });
}

QUrl MobileFileSource::suggestedSaveUrl() const
{
    const auto path = QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation))
        .filePath(AttachmentSavePaths::safeName(_name));
    return QUrl::fromLocalFile(path);
}

bool MobileFileSource::openExternal()
{
    // An explicit tap only; never dispatch an untrusted server-supplied URL.
    return _source.isLocalFile() && QFileInfo(_source.toLocalFile()).isFile()
        && QDesktopServices::openUrl(_source);
}

bool MobileFileSource::defaultSaveAvailable() const
{
#ifdef Q_OS_ANDROID
    return !MLOptions::instance()->value<bool>(DOWNLOAD_ASK, DOWNLOAD_ASK_DEFAULT)
        && !AndroidDownloadFolder::selectedFolder().isEmpty();
#else
    return false;
#endif
}

bool MobileFileSource::saveDefault()
{
#ifdef Q_OS_ANDROID
    if (!defaultSaveAvailable())
        return false;
    const auto folder = AndroidDownloadFolder::selectedFolder();
    return !folder.isEmpty() && startSave({}, folder);
#else
    return false;
#endif
}

bool MobileFileSource::saveAs(const QUrl& destination)
{
    return startSave(destination, {});
}

bool MobileFileSource::startSave(const QUrl& destination, const QString& folder)
{
    if (_saving || !_service || !_source.isLocalFile())
        return false;
    const bool provider = destination.scheme() == QLatin1String("content") || !folder.isEmpty();
    if (!destination.isLocalFile() && !provider)
        return false;
#ifndef Q_OS_ANDROID
    if (provider)
        return false;
#endif
    const QString targetPath = provider ? destination.toString(QUrl::FullyEncoded) : destination.toLocalFile();
    if (targetPath.isEmpty() && folder.isEmpty())
        return false;
    const QString sourcePath = _source.toLocalFile();
    const auto generation = _service->dataGeneration();
    const auto viewGeneration = _generation;
    const auto id = _id;
    const QPointer<AttachmentService> owner(_service);
    const auto directory = _directory;
    const auto lease = _fileLease; // Retain managed or fallback source through export.
    auto error = std::make_shared<QString>();
    const auto name = AttachmentSavePaths::safeName(_name);
    _saving = true;
    auto* worker = QThread::create([sourcePath, targetPath, provider, folder, name, directory, lease, error] {
#ifdef Q_OS_ANDROID
        if (!folder.isEmpty()) {
            if (!AndroidDownloadFolder::exportFile(folder, sourcePath, name))
                *error = tr("Cannot save to the download folder. Use Save as or choose the folder again.");
            return;
        }
#endif
        if (!provider) {
            *error = AttachmentSavePaths::copyFileAtomically(sourcePath, targetPath);
            return;
        }
        // Android's document provider owns the user-selected destination;
        // it may not support a sibling temporary file and atomic rename.
        QFile source(sourcePath);
        QFile target(targetPath);
        if (!source.open(QIODevice::ReadOnly)) {
            *error = source.errorString();
            return;
        }
        if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            *error = target.errorString();
            return;
        }
        *error = AttachmentSavePaths::copyContents(source, target);
        if (error->isEmpty() && !target.flush())
            *error = target.errorString();
    });
    // Cache only user-owned filesystem paths in the correct account.
    connect(worker, &QThread::finished, owner.data(), [owner, id, targetPath, provider, generation, error] {
        if (owner && !provider && error->isEmpty() && owner->dataGeneration() == generation)
            owner->rememberLocalFile(id, targetPath);
    });
    connect(worker, &QThread::finished, this, [this, error, viewGeneration] {
        if (_generation != viewGeneration)
            return;
        _saving = false;
        emit changed();
        emit saved(*error);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    emit changed();
    return true;
}
}
