/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "AttachedImageFile.h"
#include "ui_AttachedImageFile.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <QApplication>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QClipboard>
#include <QPointer>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QImageReader>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QRunnable>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include "chat-area/AbstractPostSource.h"
#include "backend/types/BackendFile.h"
#include "backend/AttachmentService.h"
#include "AttachmentSaveFile.h"
#include "preview-window/MediaViewer.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/ChatLogWidget.h"
#include "build-config.h"
#if BUILD_MULTIMEDIA
#include "AttachmentMediaOpener.h"
#include <qitevideo.h>
#endif
#include "Settings.h"
#include "options/MLOptions.h"
#include "ui/WidgetPreviewRequests.h"

namespace {

QSize fitImage(QSize size, QSize bounds)
{
    if (size.width() <= bounds.width() && size.height() <= bounds.height())
        return size;
    return size.scaled(bounds, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
}

QImage inlineRaster(QImage image, QSize bounds)
{
    if (image.isNull() || bounds.isEmpty())
        return image;
    const auto target = fitImage(image.size(), bounds);
    if (target != image.size()) {
        auto scaled = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (!scaled.isNull())
            return scaled;
    }
    return image;
}

template<typename Load, typename Callback>
void decodeAsync(Load load, QSize bounds, Callback callback)
{
    QThreadPool::globalInstance()->start(QRunnable::create(
        [load = std::move(load), bounds, callback = std::move(callback)]() mutable {
            auto image = load();
            const auto intrinsic = image.size();
            image = inlineRaster(std::move(image), bounds);
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app,
                    [callback = std::move(callback), image = std::move(image), intrinsic]() mutable {
                        callback(std::move(image), intrinsic);
                    }, Qt::QueuedConnection);
        }));
}

void decodeImageAsync(const QByteArray& data, std::function<void(QImage)> callback)
{
    decodeAsync([data] { return QImage::fromData(data); }, {},
        [callback = std::move(callback)](QImage image, QSize) {
            if (callback) callback(std::move(image));
        });
}

QPixmap roundedPixmap(const QPixmap& source, qreal radius)
{
    if (source.isNull() || radius <= 0) {
        return source;
    }

    QPixmap rounded(source.size());
    rounded.fill(Qt::transparent);

    QPainter painter(&rounded);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath path;
    path.addRoundedRect(QRectF(0, 0, source.width(), source.height()), radius, radius);
    painter.setClipPath(path);
    painter.drawPixmap(0, 0, source);

    return rounded;
}

QPixmap displayPixmap(const QPixmap& source, QSize logical, qreal dpr)
{
    const qreal scale = qBound(qreal(1), qreal(source.width()) / logical.width(), dpr);
    auto result = roundedPixmap(source.scaled(logical * scale, Qt::IgnoreAspectRatio,
                                              Qt::SmoothTransformation), 5.0 * scale);
    result.setDevicePixelRatio(scale);
    return result;
}

} // namespace

namespace Mattermost {


AttachedImageFile::AttachedImageFile(AttachmentService& attachments,
                                     const BackendFile& file,
                                     const QString& /*authorName*/,
                                     QWidget* parent)
    : QWidget(parent)
    , ui(new Ui::AttachedImageFile)
    , file_(file)
    , attachments(attachments)
{
    ui->setupUi(this);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    setToolTip(file.name);
    ui->imagePreview->setToolTip(file.name);

    ui->imagePreview->clear();
    ui->imagePreview->hide();

    const auto refreshPreview = [this](const QVariant&) {
        if (!tileSize.isValid()) updatePreviewPixmap();
    };
    auto* maxWidth = MLOptions::instance()->optionObject<int>(
        DOWNLOAD_IMAGE_MAX_WIDTH, DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT);
    auto* maxHeight = MLOptions::instance()->optionObject<int>(
        DOWNLOAD_IMAGE_MAX_HEIGHT, DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT);
    connect(maxWidth, &MLOptionObject::changed, this, refreshPreview);
    connect(maxHeight, &MLOptionObject::changed, this, refreshPreview);

    // Do not let the designer-time 400x300 geometry participate in the list
    // item's initial size while the image is still being downloaded.
    setFixedSize(1, 1);

    QPointer<AttachedImageFile> self(this);

    const bool isSvg =
        file.mimeType.compare(QStringLiteral("image/svg+xml"), Qt::CaseInsensitive) == 0
        || file.extension.compare(QStringLiteral("svg"), Qt::CaseInsensitive) == 0;

    auto* previewRequests = new WidgetPreviewRequests(*this);
    const auto requestThumbnailFallback = [self, previewRequests] {
        if (!self) return;
        previewRequests->enqueue([self] {
            if (!self || !self->attachments.online() || !self->sourcePixmap.isNull()) return;
            self->attachments.retrieveThumbnail(
                self->file_.id,
                [self](const QByteArray& thumbnailContents) {
                    if (!self) {
                        return;
                    }
                    if (thumbnailContents.isEmpty()) {
                        self->showPreviewFallback();
                        return;
                    }

                    decodeAsync(
                        [thumbnailContents] { return QImage::fromData(thumbnailContents); },
                        self->rasterBounds(),
                        [self](QImage image, QSize intrinsic) {
                            if (!self) {
                                return;
                            }
                            if (image.isNull()) {
                                self->showPreviewFallback();
                                return;
                            }
                            self->setPreviewPixmap(QPixmap::fromImage(std::move(image)), intrinsic);
                        });
                });
        });
    };

    // Mattermost thumbnails are only 120x100. They are useful as a fallback,
    // but using them as the primary inline source turns panoramic screenshots
    // into an unreadable strip. Use the server-generated preview (up to 1920px
    // wide) and fit that into the configured preview rectangle instead.
    //
    // SVG files deliberately stay out of the local decode path: pathological
    // SVG filter graphs were the source of the old multi-second GUI stalls.
    if (isSvg) {
        showPreviewFallback();
        return;
    }
    const auto localPath = attachments.localFilePath(file_.id);
    if (!localPath.isEmpty()) {
        // Keep disk I/O and image decoding off the GUI thread; ask the decoder
        // for a bounded inline raster rather than allocating the full image.
        showPreviewFallback(false);
        decodeAsync([localPath] {
            QImageReader reader(localPath);
            reader.setDecideFormatFromContent(true);
            if (reader.format().toLower().startsWith("svg"))
                return QImage(); // Preserve the server-side SVG rasterization boundary.
            reader.setAutoTransform(true);
            const QSize size = reader.size();
            if (!size.isEmpty() && (size.width() > 1920 || size.height() > 1920))
                reader.setScaledSize(fitImage(size, QSize(1920, 1920)));
            return reader.read();
        }, rasterBounds(), [self](QImage image, QSize intrinsic) {
            if (self && !image.isNull())
                self->setPreviewPixmap(QPixmap::fromImage(std::move(image)), intrinsic);
        });
        return;
    }
    // The attachment lives in a QListWidget row whose size hint comes from
    // this card. Give it real, bounded placeholder geometry before waiting
    // for visibility: a collapsed/hidden label can otherwise leave the index
    // widget hidden until the very preview that is waiting for its Show event.
    showPreviewFallback(false);
    const auto requestPreview = [this, self, previewRequests, requestThumbnailFallback] {
        previewRequests->clear();
        if (!this->attachments.online()) {
            if (sourcePixmap.isNull()) showPreviewFallback();
            return;
        }
        if (!sourcePixmap.isNull()) return;
        previewRequests->enqueue([self, requestThumbnailFallback] {
            if (!self || !self->attachments.online() || !self->sourcePixmap.isNull()) return;
            self->attachments.retrievePreview(
                self->file_.id,
                [self, requestThumbnailFallback](const QByteArray& previewContents) {
                    if (!self) {
                        return;
                    }
                    if (previewContents.isEmpty()) {
                        requestThumbnailFallback();
                        return;
                    }

                    decodeAsync(
                        [previewContents] { return QImage::fromData(previewContents); },
                        self->rasterBounds(),
                        [self, requestThumbnailFallback](QImage image, QSize intrinsic) {
                            if (!self) {
                                return;
                            }
                            if (image.isNull()) {
                                requestThumbnailFallback();
                                return;
                            }
                            self->setPreviewPixmap(QPixmap::fromImage(std::move(image)), intrinsic);
                        });
                });
        });
    };
    connect(&attachments, &AttachmentService::sessionChanged, this, requestPreview);
    requestPreview();
}

AttachedImageFile::~AttachedImageFile()
{
    delete ui;
}

QImage AttachedImageFile::displayedImage() const
{
    return sourcePixmap.toImage();
}

void AttachedImageFile::copyFileImageToClipboard(AttachmentService& attachments,
                                                 const QString& fileId,
                                                 const QImage& fallback)
{
    const auto copyFallback = [fallback] {
        if (!fallback.isNull()) {
            QGuiApplication::clipboard()->setImage(fallback);
        }
    };
    if (fileId.isEmpty()) {
        copyFallback();
        return;
    }

    attachments.retrieveFile(
        fileId, [copyFallback](const QByteArray& contents) {
            if (contents.isEmpty()) {
                copyFallback();
                return;
            }
            decodeImageAsync(contents, [copyFallback](QImage image) {
                if (image.isNull()) {
                    copyFallback();
                    return;
                }
                QGuiApplication::clipboard()->setImage(image);
            });
        });
}

void AttachedImageFile::saveImageAs()
{
    AttachmentSaveFile::chooseAndSave(attachments, file_.id, file_.name, this);
}

QSize AttachedImageFile::previewAspectSize() const
{
    return !file_.imageSize.isEmpty() ? file_.imageSize : intrinsicSize;
}

void AttachedImageFile::setTileSize(const QSize& size)
{
    if (tileSize == size) return;
    tileSize = size;
    updateTilePreview();
}

void AttachedImageFile::updateTilePreview()
{
    ui->imagePreview->setAlignment(Qt::AlignCenter);
    if (sourcePixmap.isNull()) {
        ui->imagePreview->setPixmap(QPixmap());
        ui->imagePreview->setText(fontMetrics().elidedText(
            file_.name, Qt::ElideMiddle, std::max(0, tileSize.width() - 12)));
        ui->imagePreview->setMargin(0);
        ui->imagePreview->setStyleSheet(QStringLiteral(
            "QLabel { border: 1px solid palette(mid); border-radius: 4px; }"));
    } else {
        ui->imagePreview->setMargin(0);
        ui->imagePreview->setStyleSheet(QString());
        const auto size = intrinsicSize.scaled(tileSize, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
        ui->imagePreview->setPixmap(displayPixmap(sourcePixmap, size, devicePixelRatioF()));
    }
    ui->imagePreview->setFixedSize(tileSize);
    ui->imagePreview->show();
    setFixedSize(tileSize);
}

QSize AttachedImageFile::rasterBounds() const
{
    // Leave room for growth within the configured limit, independent of the current column.
    return previewFitSize(QWIDGETSIZE_MAX) * devicePixelRatioF();
}

void AttachedImageFile::setPreviewPixmap(QPixmap pixmap, QSize intrinsic)
{
    intrinsicSize = intrinsic;
    sourcePixmap = std::move(pixmap);
    ui->imagePreview->setText(QString());
    ui->imagePreview->setMargin(0);
    ui->imagePreview->setStyleSheet(QString());
    updatePreviewPixmap();
    if (tileSize.isValid()) emit dimensionsChanged();
}

void AttachedImageFile::showPreviewFallback(bool notify)
{
    if (tileSize.isValid()) {
        updateTilePreview();
        return;
    }
    const int maxWidth = std::max(
        120,
        MLOptions::instance()
            ->optionObject<int>(
                DOWNLOAD_IMAGE_MAX_WIDTH, DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT)
            ->value().toInt());

    const int fitWidth = std::min(maxWidth, availableWidth);
    const int availableTextWidth = std::max(1, std::min(fitWidth, 360) - 16);
    const QString displayName = fontMetrics().elidedText(
        file_.name, Qt::ElideMiddle, availableTextWidth);

    ui->imagePreview->setPixmap(QPixmap());
    ui->imagePreview->setText(displayName);
    ui->imagePreview->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui->imagePreview->setMargin(7);
    ui->imagePreview->setStyleSheet(QStringLiteral(
        "QLabel { border: 1px solid palette(mid); border-radius: 4px; }"));
    ui->imagePreview->setFixedSize(
        std::min(fitWidth, availableTextWidth + 16),
        fontMetrics().height() + 16);
    ui->imagePreview->show();

    if (layout()) {
        layout()->activate();
        setFixedSize(layout()->sizeHint().expandedTo(QSize(1, 1)));
    } else {
        setFixedSize(ui->imagePreview->size());
    }

    updateGeometry();
    if (notify) emit dimensionsChanged();
}

void AttachedImageFile::setAvailableWidth(int width)
{
    width = std::max(1, width);
    if (availableWidth == width)
        return;
    availableWidth = width;
    if (!tileSize.isValid()) {
        if (!sourcePixmap.isNull())
            updatePreviewPixmap(false);
        else if (!ui->imagePreview->isHidden())
            showPreviewFallback(false);
    }
}

QSize AttachedImageFile::previewFitSize(int width) const
{
    const int maxWidth = std::max(1,
        MLOptions::instance()->optionObject<int>(
            DOWNLOAD_IMAGE_MAX_WIDTH, DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT)->value().toInt());
    const int maxHeight = std::max(1,
        MLOptions::instance()->optionObject<int>(
            DOWNLOAD_IMAGE_MAX_HEIGHT, DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT)->value().toInt());
    return QSize(std::min(maxWidth, std::max(1, width)), maxHeight);
}

int AttachedImageFile::previewWidthHint(int width) const
{
    if (sourcePixmap.isNull()) {
        // Same bounded placeholder width as showPreviewFallback(). A decoded
        // image later supplies its actual intrinsic geometry.
        const int maxWidth = std::max(120, previewFitSize(QWIDGETSIZE_MAX).width());
        return std::min({std::max(1, width), maxWidth, 360});
    }
    return fitImage(intrinsicSize, previewFitSize(width)).width();
}

void AttachedImageFile::updatePreviewPixmap(bool notify)
{
    if (tileSize.isValid()) {
        updateTilePreview();
        return;
    }
    if (sourcePixmap.isNull()) {
        return;
    }

    const auto size = fitImage(intrinsicSize, previewFitSize(availableWidth));
    ui->imagePreview->setPixmap(displayPixmap(sourcePixmap, size, devicePixelRatioF()));
    ui->imagePreview->setFixedSize(size);
    ui->imagePreview->show();

    if (layout()) {
        layout()->activate();
        setFixedSize(layout()->sizeHint().expandedTo(QSize(1, 1)));
    } else {
        setFixedSize(size);
    }

    updateGeometry();
    if (notify) emit dimensionsChanged();
}

void AttachedImageFile::mousePressEvent(QMouseEvent* event)
{
    _pressPosition = event->pos();
    // Let PostWidget see the press too, so a drag can select messages.
    event->ignore();
}

void AttachedImageFile::mouseReleaseEvent(QMouseEvent* event)
{
    // Windows delivers ContextMenu after the right-button release, and a drag
    // belongs to PostWidget's message selection rather than to the preview.
    if (event->button() != Qt::LeftButton
        || (event->pos() - _pressPosition).manhattanLength()
            >= QApplication::startDragDistance()) {
        event->ignore();
        return;
    }

    openPreview(attachments, file_, this);
}

namespace {

bool galleryMedia(const BackendFile& file)
{
    if (file.mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive))
        return true;
#if BUILD_MULTIMEDIA
    return file.mediaKind() != BackendFile::MediaKind::None;
#else
    return false;
#endif
}

class AttachmentGallerySource final : public MediaNavigationSource {
public:
    AttachmentGallerySource(AttachmentService& service, AbstractPostSource* source,
                            const BackendPost* post, const BackendFile& selected,
                            QWidget* borrowedPlayer, QWidget* origin)
        : source_(source), service_(&service), selected_(selected.id),
          borrowedPlayer_(borrowedPlayer), origin_(origin)
    {
        snapshot(post, selected);
        deadline_.setSingleShot(true);
        connect(&deadline_, &QTimer::timeout, this, [this] { finishScan(false); });
        const auto closeViewer = [this] {
            cancelScan();
            ++generation_;
            service_.clear();
            if (auto* widget = qobject_cast<QWidget*>(parent())) widget->close();
        };
        if (source_)
            connect(source_.data(), &QObject::destroyed, this, closeViewer);
        connect(&service, &AttachmentService::accountDataCleared, this, closeViewer);
        connect(&service, &QObject::destroyed, this, closeViewer);
        connect(&service, &AttachmentService::localFileSaved, this, [this](const QString& fileId) {
            if (!service_ || view_.key != fileId) return;
            const QString path = service_->localFilePath(fileId);
            if (view_.path == path) return;
            view_.path = path;
            // A path update is not a new decoded image or selection.
            emit changed(view_);
        });
    }

    void start() override
    {
        started_ = true;
        // Explicitly opened files must remain in the initial selection.
        for (const auto& file : files_) {
            if (file.id != selected_) continue;
            const auto type = file.mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)
                ? MediaFilter::Images : MediaFilter::Videos;
            filter_.types |= type;
            filter_.availability |= availability(file);
            emit filterAdjustmentRequested(filter_);
            break;
        }
        if (!startedLoading_) rebuild();
    }

    void setFilter(MediaFilter filter) override
    {
        if (filter_ == filter && startedLoading_) return;
        if (startedLoading_) {
            const int first = source_ ? source_->indexOfPost(firstPost_) : -1;
            const int last = source_ ? source_->indexOfPost(lastPost_) : -1;
            moreBefore_ = first >= 0 && (first > 0 || source_->canRequestBeforeFirst());
            moreAfter_ = last >= 0 && last + 1 < source_->itemCount();
        }
        filter_ = filter;
        if (started_) rebuild();
    }

    void adjacent(int direction) override
    {
        if (!service_ || view_.navigating || !direction)
            return;
        // A fast wheel event can span several files. Clamp within the known
        // window and decode only the destination, including after a page load.
        const int next = visible_.isEmpty() ? -1
            : qBound(0, index_ + direction, int(visible_.size()) - 1);
        if (next != index_) {
            index_ = next;
            load();
            return;
        }
        if (!source_ || !(filter_.types & (MediaFilter::Images | MediaFilter::Videos))
            || !(filter_.availability & (MediaFilter::Complete | MediaFilter::Remote))
            || !(direction < 0 ? view_.moreBefore : view_.moreAfter)) {
            emit changed(view_);
            return;
        }
        view_.navigating = true;
        cursor_ = direction < 0 ? firstPost_ : lastPost_;
        direction_ = direction < 0 ? -1 : 1;
        extraSteps_ = direction - direction_;
        scheduleScan();
        emit changed(view_);
    }

    bool enqueueAdjacent(int direction) override
    {
        if (!view_.navigating) return false;
        if (direction * direction_ >= 0) {
            extraSteps_ = qBound(-39, extraSteps_ + direction, 39);
            return true;
        }
        cancelScan();
        adjacent(direction);
        return true;
    }

    void retry() override
    {
        if (!view_.navigating && index_ >= 0 && index_ < visible_.size()) load();
    }

    bool saveAs(QWidget* parent) override
    {
        if (!service_ || index_ < 0 || index_ >= visible_.size()) return true;
        const auto& file = files_[visible_[index_]];
        QString path = service_->localFilePath(file.id);
#if BUILD_MULTIMEDIA
        if (path.isEmpty() && file.mediaKind() != BackendFile::MediaKind::None)
            path = AttachmentMediaOpener::instance(*service_).cachedFilePath(AttachmentMediaOpener::sourceFor(file));
#endif
        AttachmentSaveFile::chooseAndSave(*service_, file.id, file.name, parent, path);
        return true;
    }

private:
    int availability(const BackendFile& file) const
    {
        if (!service_) return MediaFilter::Remote;
        if (!service_->localFilePath(file.id).isEmpty()
            || service_->hasCachedOriginal(file.id)) return MediaFilter::Complete;
#if BUILD_MULTIMEDIA
        if (file.mediaKind() != BackendFile::MediaKind::None
            && !AttachmentMediaOpener::instance(*service_).cachedFilePath(
                AttachmentMediaOpener::sourceFor(file)).isEmpty()) return MediaFilter::Complete;
#endif
        return MediaFilter::Remote;
    }

    bool matches(const BackendFile& file) const
    {
        if (!galleryMedia(file)) return false;
        const auto type = file.mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive)
            ? MediaFilter::Images : MediaFilter::Videos;
        const int all = MediaFilter::Remote | MediaFilter::Complete;
        return (filter_.types & type) && ((filter_.availability & all) == all
            || (filter_.availability & availability(file)));
    }

    // Keep a bounded window for immediate navigation and the position label.
    // Only post identities survive a range request, never row indices or post pointers.
    void snapshot(const BackendPost* post, const BackendFile& selected)
    {
        files_.clear();
        firstPost_.clear();
        lastPost_.clear();
        QSet<QString> seen;
        const auto append = [&](const BackendPost& row) {
            if (row.isDeleted) return;
            for (const auto& file : row.files) {
                if (galleryMedia(file) && !seen.contains(file.id)) {
                    seen.insert(file.id);
                    files_.append(file);
                }
            }
        };
        const int center = source_ && post ? source_->indexOfPost(post->id) : -1;
        moreBefore_ = moreAfter_ = false;
        if (center >= 0) {
            int first = center, last = center;
            while (first > 0 && center - first < blockSize && source_->isAvailable(first - 1))
                --first;
            while (last + 1 < source_->itemCount() && last - center < blockSize
                   && source_->isAvailable(last + 1))
                ++last;
            firstPost_ = source_->postIdAt(first);
            lastPost_ = source_->postIdAt(last);
            moreBefore_ = first > 0 || source_->canRequestBeforeFirst();
            moreAfter_ = last + 1 < source_->itemCount();
            for (int i = first; i <= last; ++i) {
                if (i == center) append(*post);
                else if (auto* row = source_->postAt(i)) append(*row);
            }
        } else if (post) {
            append(*post);
        }
        if (!seen.contains(selected.id))
            files_.append(selected);
    }

    void cancelScan()
    {
        deadline_.stop();
        ++scanGeneration_;
        disconnect(completion_);
        view_.navigating = false;
    }

    void finishScan(bool exhausted)
    {
        cancelScan();
        if (exhausted) {
            if (direction_ < 0) view_.moreBefore = moreBefore_ = false;
            else view_.moreAfter = moreAfter_ = false;
        }
        emit changed(view_);
    }

    void scheduleScan(bool afterRequest = false)
    {
        // A cached range may finish synchronously, before the source settles
        // its projection. Resume on the next turn and re-locate the cursor.
        QTimer::singleShot(0, this, [this, generation = scanGeneration_, afterRequest] {
            if (generation == scanGeneration_ && source_ && service_)
                scan(afterRequest);
        });
    }

    void scan(bool afterRequest)
    {
        const int anchor = source_->indexOfPost(cursor_);
        if (anchor < 0) return finishScan(false);
        int row = anchor + direction_;
        for (int n = 0; n < blockSize; ++n, row += direction_) {
            const bool prepend = row < 0 && source_->canRequestBeforeFirst();
            if (!prepend && (row < 0 || row >= source_->itemCount()))
                return finishScan(true);
            if (prepend || !source_->isAvailable(row)) {
                // A failed/offline request must not spin. Another arrow press retries.
                if (afterRequest && n == 0) return finishScan(false);
                // Compatibility sources can decline a prepend while offline.
                deadline_.start(30000);
                const auto resume = [this] {
                    deadline_.stop();
                    disconnect(completion_);
                    scheduleScan(true);
                };
                using Reason = AbstractPostSource::RequestReason;
                if (prepend) {
                    completion_ = connect(source_.data(), &AbstractPostSource::beforeFirstRequestFinished,
                                          this, resume);
                    source_->requestBeforeFirst(Reason::Scroll, 0);
                } else {
                    completion_ = connect(source_.data(), &AbstractPostSource::rangeRequestFinished,
                        this, [row, resume](int first, int last) {
                            if (first == row && last == row) resume();
                        });
                    source_->requestRange(row, row, Reason::Scroll, 0);
                }
                return;
            }
            const auto* post = source_->postAt(row);
            if (!post || post->id.isEmpty()) return finishScan(false);
            cursor_ = post->id;
            if (post->isDeleted) continue;
            const BackendFile* match = nullptr;
            for (const auto& file : post->files) {
                if (file.id == selected_ || !matches(file)) continue;
                match = &file;
                if (direction_ > 0) break;
            }
            if (match) {
                selected_ = match->id;
                snapshot(post, *match);
                rebuild(extraSteps_);
                return;
            }
        }
        scheduleScan();
    }

    void rebuild(int extraSteps = 0)
    {
        cancelScan();
        startedLoading_ = true;
        visible_.clear();
        int selectedIndex = -1;
        for (int i = 0; i < files_.size(); ++i) {
            const auto& file = files_[i];
            if (!matches(file)) continue;
            if (file.id == selected_) selectedIndex = visible_.size();
            visible_.append(i);
        }
        if (visible_.isEmpty()) {
            ++generation_;
            index_ = -1;
            view_ = {};
            view_.moreBefore = moreBefore_;
            view_.moreAfter = moreAfter_;
            view_.state = State::Empty;
            view_.error = tr("No matching media");
            emit changed(view_);
            return;
        }
        index_ = selectedIndex >= 0
            ? qBound(0, selectedIndex + extraSteps, int(visible_.size()) - 1) : 0;
        if (view_.key == files_[visible_[index_]].id) {
            view_.moreBefore = moreBefore_;
            view_.moreAfter = moreAfter_;
            view_.index = index_ + 1;
            view_.total = visible_.size();
            emit changed(view_);
        } else {
            load();
        }
    }

    void load()
    {
        if (!service_ || index_ < 0 || index_ >= visible_.size()) return;
        const auto file = files_[visible_[index_]];
        const auto generation = ++generation_;
        selected_ = file.id;
        view_ = {};
        view_.moreBefore = moreBefore_;
        view_.moreAfter = moreAfter_;
        view_.key = file.id;
        view_.name = file.name;
        view_.index = index_ + 1;
        view_.total = visible_.size();
        view_.revision = generation;
        view_.path = service_->localFilePath(file.id);
        view_.imageSize = file.imageSize;
        const QPointer<AttachmentGallerySource> guard(this);
        const QPointer<AttachmentService> service(service_);
#if BUILD_MULTIMEDIA
        if (file.mediaKind() != BackendFile::MediaKind::None) {
            view_.state = State::Ready;
            const auto url = AttachmentMediaOpener::sourceFor(file);
            const bool audio = file.mediaKind() == BackendFile::MediaKind::Audio;
            if (borrowedPlayer_) {
                const QPointer<QWidget> borrowed = borrowedPlayer_;
                const QPointer<QWidget> origin = origin_;
                borrowedPlayer_.clear();
                view_.video = [borrowed](QWidget* parent, std::function<void()>) -> QWidget* {
                    if (!borrowed) return nullptr;
                    borrowed->setParent(parent);
                    return borrowed;
                };
                view_.videoReturn = [origin](QWidget* player) {
                    if (!origin) return false;
                    player->setParent(origin);
                    player->show();
                    return true;
                };
                emit changed(view_);
                return;
            }
            view_.video = [service, url, audio](QWidget* parent, std::function<void()> fullscreen) -> QWidget* {
                return service ? ITEVideoController::createPlayer(url, &AttachmentMediaOpener::instance(*service),
                    parent, std::move(fullscreen), 0, audio, audio, !audio) : nullptr;
            };
            emit changed(view_);
            return;
        }
#endif
        view_.state = State::Loading;
        view_.quietLoading = !view_.path.isEmpty() || service_->hasCachedOriginal(file.id);
        emit changed(view_);
        const auto valid = [guard, generation] { return guard && guard->generation_ == generation; };
        const auto finish = [guard, valid](QImage image) {
            if (!valid()) return;
            guard->view_.image = std::move(image);
            ++guard->view_.revision;
            guard->view_.state = guard->view_.image.isNull() ? State::Failed : State::Ready;
            guard->view_.error = guard->view_.image.isNull() ? tr("Image unavailable") : QString();
            emit guard->changed(guard->view_);
        };
        const auto preview = [service, valid, file, finish] {
            if (!valid() || !service) return;
            service->retrievePreview(file.id, [valid, finish](const QByteArray& data) {
                if (!valid()) return;
                if (data.isEmpty()) finish({});
                else decodeImageAsync(data, finish);
            });
        };
        if (file.mimeType.compare(QLatin1String("image/svg+xml"), Qt::CaseInsensitive) == 0
            || file.extension.compare(QLatin1String("svg"), Qt::CaseInsensitive) == 0) {
            // Retain the server rasterization boundary for untrusted SVGs.
            preview();
            return;
        }
        const auto original = [valid, finish, preview](const QByteArray& data) {
            if (!valid()) return;
            if (data.isEmpty()) { preview(); return; }
            decodeImageAsync(data, [valid, finish, preview](QImage image) {
                if (!valid()) return;
                if (image.isNull()) preview();
                else finish(std::move(image));
            });
        };
        if (!view_.path.isEmpty()) {
            const auto path = view_.path;
            QThreadPool::globalInstance()->start(QRunnable::create([path, original] {
                QFile file(path);
                const auto data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
                if (auto* app = QCoreApplication::instance())
                    QMetaObject::invokeMethod(app, [original, data] { original(data); }, Qt::QueuedConnection);
            }));
        } else {
            service_->retrieveFile(file.id, original);
        }
    }

    static constexpr int blockSize = 64;
    QPointer<AbstractPostSource> source_;
    QTimer deadline_;
    QMetaObject::Connection completion_;
    QString firstPost_, lastPost_, cursor_;
    int direction_ = 0;
    int extraSteps_ = 0;
    quint64 scanGeneration_ = 0;
    bool moreBefore_ = false, moreAfter_ = false;
    QPointer<AttachmentService> service_;
    QVector<BackendFile> files_;
    QString selected_;
    QPointer<QWidget> borrowedPlayer_, origin_;
    QVector<int> visible_;
    int index_ = -1;
    quint64 generation_ = 0;
    bool started_ = false;
    bool startedLoading_ = false;
    MediaFilter filter_;
    View view_;
};

} // namespace

MediaNavigationSource* AttachedImageFile::createGallery(AttachmentService& service,
    AbstractPostSource* source, const BackendPost* post, const BackendFile& selected,
    QWidget* borrowedPlayer, QWidget* origin)
{
    return new AttachmentGallerySource(service, source, post, selected, borrowedPlayer, origin);
}

bool AttachedImageFile::tryOpenMedia(AttachmentService& attachments, const BackendFile& file,
                                     QWidget* owner)
{
    if (!galleryMedia(file)) return false;
    openPreview(attachments, file, owner);
    return true;
}

void AttachedImageFile::openPreview(AttachmentService& attachments, const BackendFile& selected,
                                    QWidget* owner, QWidget* borrowedPlayer, bool fullscreen)
{
    PostWidget* post = nullptr;
    ChatLogWidget* log = nullptr;
    for (auto* widget = owner; widget; widget = widget->parentWidget()) {
        if (!post) post = qobject_cast<PostWidget*>(widget);
        if (!log) log = qobject_cast<ChatLogWidget*>(widget);
    }
    MediaViewer::showImage({}, selected.name, createGallery(attachments, log ? log->source() : nullptr,
        post ? &post->post : nullptr, selected, borrowedPlayer, owner), fullscreen);
}

} /* namespace Mattermost */
