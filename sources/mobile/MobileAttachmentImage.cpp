// SPDX-License-Identifier: MIT
#include "MobileAttachmentImage.h"
#include "backend/ExternalImagePolicy.h"
#include "graphics/ExternalImageDecode.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QImageReader>
#include <QPainter>
#include <QThreadPool>
#include <QTimer>
#include <utility>

namespace Mattermost {
namespace {
QImage decodeRaster(QIODevice& device, int maxEdge)
{
    QImageReader reader(&device);
    reader.setDecideFormatFromContent(true);
    const auto format = reader.format().toLower();
    if (format.isEmpty() || format.startsWith("svg")) return {};
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.isValid() && (size.width() > maxEdge || size.height() > maxEdge))
        reader.setScaledSize(size.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio));
    auto image = reader.read();
    if (image.width() > maxEdge || image.height() > maxEdge)
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

QImage decodeRaster(QByteArray data, int maxEdge)
{
    QBuffer buffer(&data);
    return buffer.open(QIODevice::ReadOnly) ? decodeRaster(buffer, maxEdge) : QImage();
}
}
MobileAttachmentImage::MobileAttachmentImage(QQuickItem* parent) : QQuickPaintedItem(parent) {}

void MobileAttachmentImage::setService(QObject* value)
{
    auto* next = qobject_cast<AttachmentService*>(value);
    if (_service == next) return;
    if (_service) disconnect(_service.data(), nullptr, this, nullptr);
    _service = next;
    if (_service) {
        connect(next, &AttachmentService::sessionChanged, this, [this] {
            ++_generation;
            _loading = false;
            _deferredStage.reset();
            _loadPending = !ready();
            emit statusChanged();
            if (_loadPending) scheduleLoad();
        });
        connect(next, &AttachmentService::accountDataCleared, this, [this] { reset(); });
        connect(next, &AttachmentService::externalImagePolicyChanged, this, [this] {
            if (!_externalUrl.isEmpty()) reset();
        });
        connect(next, &QObject::destroyed, this, [this] { _service.clear(); reset(); emit serviceChanged(); });
    }
    reset();
    emit serviceChanged();
}
void MobileAttachmentImage::setFileId(const QString& id)
{
    if (_fileId == id) return;
    _fileId = id;
    reset();
    emit fileIdChanged();
}
void MobileAttachmentImage::setLocalFile(const QUrl& value)
{
    const auto next = value.isLocalFile() ? value : QUrl();
    if (_localFile == next) return;
    _localFile = next;
    reset();
    emit localFileChanged();
}

void MobileAttachmentImage::setExternalUrl(const QUrl& value)
{
    const auto next = ExternalImagePolicy::url(value.toString(QUrl::FullyEncoded));
    if (_externalUrl == next) return;
    _externalUrl = next;
    reset();
    emit externalUrlChanged();
}

void MobileAttachmentImage::setFullSize(bool value)
{
    if (_fullSize == value) return;
    _fullSize = value;
    reset();
    emit fullSizeChanged();
}
void MobileAttachmentImage::setAllowOriginal(bool value)
{
    if (_allowOriginal == value) return;
    _allowOriginal = value;
    reset();
    emit allowOriginalChanged();
}
void MobileAttachmentImage::reset()
{
    ++_generation;
    _image = QImage();
    _loading = false;
    _loadPending = true;
    _deferredStage.reset();
    update();
    emit statusChanged();
    scheduleLoad();
}
void MobileAttachmentImage::setPreviewLoadingEnabled(bool enabled)
{
    if (_previewLoadingEnabled == enabled) return;
    _previewLoadingEnabled = enabled;
    emit previewLoadingEnabledChanged();
    if (enabled) scheduleLoad();
}

void MobileAttachmentImage::scheduleLoad()
{
    if (_scheduled) return;
    _scheduled = true;
    QTimer::singleShot(0, this, [this] {
        _scheduled = false;
        if (!_previewLoadingEnabled || !_loadPending || ready() || _loading) return;
        if (_deferredStage && _service && _service->online()) {
            const auto stage = *_deferredStage;
            _deferredStage.reset();
            _loadPending = false;
            _loading = true;
            emit statusChanged();
            request(stage, ++_generation);
            return;
        }
        if (!_externalUrl.isEmpty()) {
            if (_service && _service->online()) {
                _loadPending = false;
                _loading = true;
                emit statusChanged();
                request(External, ++_generation);
            }
            return;
        }
        const auto path = !_localFile.isEmpty() ? _localFile.toLocalFile()
            : _service && !_fileId.isEmpty() ? _service->localFilePath(_fileId) : QString();
        if (!path.isEmpty()) {
            _loadPending = false;
            _loading = true;
            emit statusChanged();
            const auto generation = ++_generation;
            const int maxEdge = _fullSize ? 4096 : 640;
            const QPointer<MobileAttachmentImage> guard(this);
            QThreadPool::globalInstance()->start([guard, path, generation, maxEdge] {
                QFile file(path);
                auto image = file.open(QIODevice::ReadOnly) ? decodeRaster(file, maxEdge) : QImage();
                if (auto* app = QCoreApplication::instance())
                    QMetaObject::invokeMethod(app, [guard, generation, image = std::move(image)]() mutable {
                        if (guard) guard->decoded(Local, generation, std::move(image));
                    }, Qt::QueuedConnection);
            });
            return;
        }
        if (!_service || !_service->online() || _fileId.isEmpty()) return;
        _loadPending = false;
        _loading = true;
        emit statusChanged();
        request(_fullSize && _allowOriginal ? Original : Preview, ++_generation);
    });
}
void MobileAttachmentImage::request(Stage stage, quint64 generation)
{
    if (!_service || !_service->online() || generation != _generation) return;
    const QPointer<MobileAttachmentImage> guard(this);
    const int maxEdge = _fullSize ? 4096 : 640;
    auto received = [guard, stage, generation, maxEdge](const QByteArray& bytes) {
        if (!guard || generation != guard->_generation) return;
        if (bytes.isEmpty()) { guard->decoded(stage, generation, {}); return; }
        QThreadPool::globalInstance()->start([guard, stage, generation, maxEdge, bytes] {
            QImage image = stage == External ? ExternalImageDecode::raster(bytes, maxEdge)
                                               : decodeRaster(bytes, maxEdge);
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app, [guard, stage, generation, image = std::move(image)]() mutable {
                    if (guard) guard->decoded(stage, generation, std::move(image));
                }, Qt::QueuedConnection);
        });
    };
    switch (stage) {
    case Original: _service->retrieveFile(_fileId, std::move(received)); break;
    case Preview: _service->retrievePreview(_fileId, std::move(received)); break;
    case Thumbnail: _service->retrieveThumbnail(_fileId, std::move(received)); break;
    case External: _service->retrieveExternalImage(_externalUrl, std::move(received)); break;
    case Local: break;
    }
}
void MobileAttachmentImage::decoded(Stage stage, quint64 generation, QImage image)
{
    if (generation != _generation || (!_service && _localFile.isEmpty())) return;
    if (image.isNull() && stage != Local && stage != External && stage != Thumbnail && _service && _service->online()) {
        const auto next = stage == Original ? Preview : Thumbnail;
        if (_previewLoadingEnabled) {
            request(next, generation);
            return;
        }
        _deferredStage = next;
        _loadPending = true;
    }
    _image = std::move(image);
    _loading = false;
    update();
    emit statusChanged();
}
void MobileAttachmentImage::setViewScale(qreal value)
{
    if (qFuzzyCompare(_viewScale, value)) return;
    _viewScale = value;
    update();
    emit viewChanged();
}
void MobileAttachmentImage::setViewOffset(const QPointF& value)
{
    if (_viewOffset == value) return;
    _viewOffset = value;
    update();
    emit viewChanged();
}
void MobileAttachmentImage::paint(QPainter* painter)
{
    if (_image.isNull()) return;
    const QSizeF size = QSizeF(_image.size()).scaled(boundingRect().size(), Qt::KeepAspectRatio) * _viewScale;
    const QRectF target((width()-size.width())/2 + _viewOffset.x(),
                        (height()-size.height())/2 + _viewOffset.y(), size.width(), size.height());
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->drawImage(target, _image);
}
}
