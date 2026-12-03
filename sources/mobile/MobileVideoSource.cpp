// SPDX-License-Identifier: MIT
#include "MobileVideoSource.h"
#include <QFile>
#include <QTimer>

namespace Mattermost {
MobileVideoSource::~MobileVideoSource()
{
    ++_generation;
    if (_reply) _reply->abort();
}
void MobileVideoSource::setService(QObject* value)
{
    auto* next = qobject_cast<AttachmentService*>(value);
    if (_service == next) return;
    if (_service) disconnect(_service.data(), nullptr, this, nullptr);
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
void MobileVideoSource::setFileId(const QString& id)
{
    if (_id == id) return;
    _id = id;
    reset();
    schedule();
    emit fileIdChanged();
}
void MobileVideoSource::retry()
{
    reset();
    schedule();
}
void MobileVideoSource::reset()
{
    ++_generation;
    auto reply = _reply;
    _reply.clear();
    if (reply) reply->abort();
    const auto oldPath = _source.toLocalFile();
    _source = QUrl();
    _loading = false;
    _error.clear();
    emit changed();
    if (!oldPath.isEmpty()) QFile::remove(oldPath);
}
void MobileVideoSource::schedule()
{
    if (_scheduled) return;
    _scheduled = true;
    QTimer::singleShot(0, this, [this] {
        _scheduled = false;
        if (_id.isEmpty() || _loading || !_source.isEmpty()) return;
        if (!_service || !_service->online() || !_directory.isValid()) {
            _error = tr("Video unavailable");
            emit changed();
            return;
        }
        const quint64 generation = ++_generation;
        const QString path = _directory.filePath(QString::number(generation) + QStringLiteral(".media"));
        _loading = true;
        emit changed();
        const QPointer<MobileVideoSource> self(this);
        _reply = _service->downloadToFile(_id, path, {},
            [self, generation, path](const QString& error) {
                if (!self || self->_generation != generation) {
                    QFile::remove(path);
                    return;
                }
                self->_reply.clear();
                self->_loading = false;
                self->_error = error;
                if (error.isEmpty()) self->_source = QUrl::fromLocalFile(path);
                emit self->changed();
            });
    });
}
}
