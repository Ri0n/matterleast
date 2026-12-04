// SPDX-License-Identifier: MIT
#include "MobileFileSource.h"
#include "chat-area/post/attachments/AttachmentSavePaths.h"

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
        if (!_service->online()) {
            _error = tr("Attachment unavailable offline");
            emit changed();
            return;
        }
        auto directory = std::make_shared<QTemporaryDir>();
        if (!directory->isValid()) {
            _error = tr("Cannot create private attachment storage");
            emit changed();
            return;
        }
        _directory = directory;
        const auto generation = ++_generation;
        const QString path = directory->filePath(AttachmentSavePaths::safeName(_name));
        _loading = true;
        emit changed();
        const QPointer<MobileFileSource> self(this);
        _reply = _service->downloadToFile(_id, path,
            [self, generation](qint64 received, qint64 total) {
                if (self && self->_generation == generation) {
                    self->_progress = total > 0 ? qBound<qreal>(0, qreal(received) / total, 1) : 0;
                    emit self->changed();
                }
            }, [self, generation, path, directory](const QString& error) {
                if (!self || self->_generation != generation)
                    return;
                self->_reply.clear();
                self->_loading = false;
                self->_error = error;
                if (error.isEmpty()) {
                    self->_source = QUrl::fromLocalFile(path);
                    self->_progress = 1;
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

bool MobileFileSource::saveAs(const QUrl& destination)
{
    if (_saving || !_service || !_source.isLocalFile())
        return false;
    const bool provider = destination.scheme() == QLatin1String("content");
    if (!destination.isLocalFile() && !provider)
        return false;
#ifndef Q_OS_ANDROID
    if (provider)
        return false;
#endif
    const QString targetPath = provider ? destination.toString(QUrl::FullyEncoded) : destination.toLocalFile();
    if (targetPath.isEmpty())
        return false;
    const QString sourcePath = _source.toLocalFile();
    const auto generation = _service->dataGeneration();
    const auto viewGeneration = _generation;
    const auto id = _id;
    const QPointer<AttachmentService> owner(_service);
    const auto directory = _directory; // Retain the private source through the explicit export.
    auto error = std::make_shared<QString>();
    _saving = true;
    emit changed();
    auto* worker = QThread::create([sourcePath, targetPath, provider, directory, error] {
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
    return true;
}
}
