// SPDX-License-Identifier: MIT
#include "MobileFileSource.h"
#include "backend/PlainTextAttachment.h"
#include "chat-area/post/attachments/AttachmentSavePaths.h"
#include "backend/AttachmentDownloadIndex.h"
#ifdef Q_OS_ANDROID
#include "AndroidDownloadFolder.h"
#include "options/MLOptions.h"
#include "Settings.h"
#endif

#include <QCoreApplication>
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
void MobileFileSource::updateMetadata(const QUrl& source, const QVariantMap& changes)
{
    if (_service && !_source.isEmpty() && source == _source)
        _service->updateMediaMetadata(_id, changes);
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
#ifdef Q_OS_ANDROID
    _providerFolder.clear();
    _providerUri.clear();
#endif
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
        const auto generation = ++_generation;
#ifdef Q_OS_ANDROID
        const auto folder = AndroidDownloadFolder::destination();
        const auto documents = AttachmentDownloadIndex::instance().providerDocuments(
            _service->downloadScope(), _id, folder, _size);
        if (!documents.isEmpty()) {
            auto directory = std::make_shared<QTemporaryDir>();
            if (directory->isValid()) {
                const auto path = directory->filePath(AttachmentSavePaths::safeName(_name));
                auto restored = std::make_shared<QString>();
                _directory = directory;
                _loading = true;
                auto* worker = QThread::create([directory, documents, folder, path, restored] {
                    for (const auto& document : documents) {
                        if (AndroidDownloadFolder::restoreFile(folder, document, path)) {
                            *restored = document.uri;
                            break;
                        }
                    }
                });
                connect(worker, &QThread::finished, this,
                        [this, directory, generation, folder, path, restored] {
                    if (_generation != generation)
                        return;
                    _loading = false;
                    if (!restored->isEmpty() && folder == AndroidDownloadFolder::destination()) {
                        _providerFolder = folder;
                        _providerUri = *restored;
                        _source = QUrl::fromLocalFile(path);
                        _progress = 1;
                        emit changed();
                    } else {
                        _directory.reset();
                        loadOriginal(generation);
                    }
                });
                connect(worker, &QThread::finished, worker, &QObject::deleteLater);
                worker->start();
                emit changed();
                return;
            }
        }
#endif
        loadOriginal(generation);
    });
}

void MobileFileSource::loadOriginal(quint64 generation)
{
    if (!_service || _generation != generation)
        return;
    const QString cached = _service->localFilePath(_id, _size >= 0 ? _size : -1);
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
}

QUrl MobileFileSource::suggestedSaveUrl() const
{
    const auto path = QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation))
        .filePath(AttachmentSavePaths::safeName(_name));
    return QUrl::fromLocalFile(path);
}

QVariantMap MobileFileSource::textPreview(const QString& mime) const
{
    if (!_source.isLocalFile()) return {};
    const auto text = plainTextAttachment(_source.toLocalFile(), mime);
    return text ? QVariantMap{{"text", *text}} : QVariantMap{};
}

bool MobileFileSource::openExternal()
{
    // An explicit tap only; never dispatch an untrusted server-supplied URL.
    if (_saving || !_source.isLocalFile() || !QFileInfo(_source.toLocalFile()).isFile())
        return false;
#ifdef Q_OS_ANDROID
    const auto folder = AndroidDownloadFolder::destination();
    if (!folder.isEmpty()) {
        if (_providerFolder == folder && !_providerUri.isEmpty())
            return AndroidDownloadFolder::openFile(folder, _providerUri);
        return startSave({}, folder, true);
    }
#endif
    return QDesktopServices::openUrl(_source);
}

bool MobileFileSource::defaultSaveAvailable() const
{
#ifdef Q_OS_ANDROID
    return !MLOptions::instance()->value<bool>(DOWNLOAD_ASK, DOWNLOAD_ASK_DEFAULT)
        && !AndroidDownloadFolder::destination().isEmpty();
#else
    return false;
#endif
}

bool MobileFileSource::saveDefault()
{
#ifdef Q_OS_ANDROID
    if (!defaultSaveAvailable())
        return false;
    const auto folder = AndroidDownloadFolder::destination();
    if (folder.isEmpty())
        return false;
    if (folder == _providerFolder && !_providerUri.isEmpty()) {
        emit saved({});
        return true;
    }
    return startSave({}, folder);
#else
    return false;
#endif
}

bool MobileFileSource::saveAs(const QUrl& destination)
{
    return startSave(destination, {});
}

bool MobileFileSource::startSave(const QUrl& destination, const QString& folder, bool openAfter)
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
    const auto directory = _directory; // Retain the private source through the explicit export.
    auto error = std::make_shared<QString>();
    const auto name = AttachmentSavePaths::safeName(_name);
#ifndef Q_OS_ANDROID
    Q_UNUSED(openAfter);
    Q_UNUSED(name);
#endif
    const auto scopeKey = _service->downloadScope();
    const qint64 sourceSize = QFileInfo(sourcePath).size();
    QSharedPointer<AttachmentDownloadIndex::ProviderReservation> reservation;
    auto exported = std::make_shared<AttachmentDownloadIndex::ProviderDocument>();
#ifdef Q_OS_ANDROID
    if (!folder.isEmpty()) {
        const int budget = MLOptions::instance()->value<int>(DOWNLOAD_MAX_MB, DOWNLOAD_MAX_MB_DEFAULT);
        reservation = AttachmentDownloadIndex::instance().reserveProvider(
            scopeKey, id, folder, sourceSize, qint64(budget) * 1024 * 1024, *error);
        if (!reservation) {
            emit saved(*error);
            return true; // Report a handled rejection, not a request for Save as.
        }
    }
#endif
    _saving = true;
    auto* worker = QThread::create([sourcePath, targetPath, provider, folder, name, directory, error, exported, sourceSize] {
#ifdef Q_OS_ANDROID
        if (!folder.isEmpty()) {
            *exported = AndroidDownloadFolder::exportFile(folder, sourcePath, name, sourceSize);
            if (exported->uri.isEmpty())
                *error = tr("Cannot save to the download folder. Use Save as or choose the folder again.");
            return;
        }
#else
        Q_UNUSED(sourceSize);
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
    // The application owns export completion and its reservation even when
    // the popup closes. Index the completed document under the verified scope
    // captured before starting; do not open it after a session replacement.
    const QPointer<MobileFileSource> self(this);
    connect(worker, &QThread::finished, QCoreApplication::instance(),
        [self, owner, id, targetPath, provider, generation, viewGeneration, error,
         folder, scopeKey, reservation, exported, openAfter] {
        const bool sameAccount = owner && owner->dataGeneration() == generation;
        if (error->isEmpty() && sameAccount && !provider)
            owner->rememberLocalFile(id, targetPath);
        if (error->isEmpty() && reservation
            && !AttachmentDownloadIndex::instance().recordProvider(
                reservation, scopeKey, id, folder, *exported)) {
            *error = tr("File saved, but the download index could not be updated");
        }
#ifdef Q_OS_ANDROID
        if (error->isEmpty() && openAfter && sameAccount
            && !AndroidDownloadFolder::openFile(folder, exported->uri))
            *error = tr("File saved, but no application could open it");
#endif
        if (!self || self->_generation != viewGeneration)
            return;
        self->_saving = false;
#ifdef Q_OS_ANDROID
        if (!exported->uri.isEmpty()) {
            self->_providerFolder = folder;
            self->_providerUri = exported->uri;
        }
#endif
        emit self->changed();
        emit self->saved(*error);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
    emit changed();
    return true;
}
}
