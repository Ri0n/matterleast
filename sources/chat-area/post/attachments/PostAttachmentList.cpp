/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * MatterLeast is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with MatterLeast. if not, see https://www.gnu.org/licenses/.
 */

#include "PostAttachmentList.h"
#include "ui_PostAttachmentList.h"

#include <algorithm>

#include <QDebug>
#include <QFontMetrics>
#include <QPainter>
#include <QPalette>
#include <QToolButton>
#include <QEvent>
#include <QLabel>
#include <QListWidgetItem>
#include <QLayout>
#include <QSizePolicy>
#include <QTimer>
#include "AttachedBinaryFile.h"
#include "CompactAttachmentRow.h"
#include "AttachedImageFile.h"
#include "AttachedVideoFile.h"
#include "backend/types/BackendFile.h"
#include "backend/AttachmentService.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/ImageGridLayout.h"
#include "Settings.h"
#include "options/MLOptions.h"

namespace Mattermost {

namespace {


// Keep the existing attachment widgets as independent mouse/context-menu
// targets. The group is just a single geometry row in the outer file list.
class ImageAttachmentGrid final : public QWidget
{
public:
    using QWidget::QWidget;

    void addImage(AttachedImageFile* image) { images.append(image); }

    ImageGridLayout::Result geometryForWidth(int availableWidth) const
    {
        ImageGridLayout::Options options;
        options.maxWidth = std::min(availableWidth, std::max(1,
            MLOptions::instance()->optionObject<int>(
                DOWNLOAD_IMAGE_MAX_WIDTH, DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT)->value().toInt()));
        options.maxRowHeight = std::min(options.maxRowHeight, std::max(1,
            MLOptions::instance()->optionObject<int>(
                DOWNLOAD_IMAGE_MAX_HEIGHT, DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT)->value().toInt()));
        QVector<QSize> sizes;
        sizes.reserve(images.size());
        for (auto* image : images) sizes.append(image->previewAspectSize());
        return ImageGridLayout::calculate(sizes, options);
    }

    QSize reflow(int availableWidth)
    {
        const auto geometry = geometryForWidth(availableWidth);
        for (int i = 0; i < images.size(); ++i) {
            images[i]->setTileSize(geometry.items[i].size());
            images[i]->move(geometry.items[i].topLeft());
            images[i]->show();
        }
        setFixedSize(geometry.size);
        return geometry.size;
    }

private:
    QVector<AttachedImageFile*> images;
};

// A presentation-only overlay follows its own card, never the post's
// geometry. Mouse interaction continues to reach the existing media widget.
class UploadBadge final : public QLabel
{
public:
    UploadBadge(QWidget* card, bool centered) : QLabel(card), centered_(centered)
    {
        setObjectName(QStringLiteral("attachmentUploadBadge"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAlignment(Qt::AlignCenter);
        setMargin(4);
        setStyleSheet(QStringLiteral("QLabel { background: palette(window); color: palette(window-text); border: 1px solid palette(mid); border-radius: 5px; }"));
        card->installEventFilter(this);
        hide();
    }

    void setStatus(const QString& value)
    {
        setText(value);
        setToolTip(value);
        setVisible(!value.isEmpty());
        reposition();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == parentWidget()
            && (event->type() == QEvent::Resize || event->type() == QEvent::Show
                || event->type() == QEvent::LayoutRequest))
            reposition();
        return false;
    }

private:
    void reposition()
    {
        auto* card = parentWidget();
        if (!card || isHidden())
            return;
        const int w = std::min(sizeHint().width(), card->width());
        const int h = std::min(sizeHint().height(), card->height());
        resize(std::max(1, w), std::max(1, h));
        move(centered_ ? std::max(0, (card->width() - width()) / 2)
                       : std::max(0, card->width() - width() - 4),
             centered_ ? std::max(0, (card->height() - height()) / 2) : 0);
        raise();
    }
    bool centered_;
};

bool isImage(const BackendFile* file)
{
    return file->mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive);
}

// Reuse the link-coloured Show more/less interaction used for quotes, without
// introducing a second widget with a stylesheet that breaks palette themes.
class AttachmentExpandLink final : public QToolButton
{
public:
    using QToolButton::QToolButton;

    QSize sizeHint() const override
    {
        return fontMetrics().size(Qt::TextShowMnemonic, text());
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave
            || event->type() == QEvent::PaletteChange) {
            _hovered = event->type() == QEvent::Enter;
            update();
        }
        return QToolButton::event(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setPen(palette().color(QPalette::Link));
        painter.setOpacity(_hovered ? 1.0 : 0.8);
        QFont labelFont = font();
        labelFont.setUnderline(hasFocus());
        painter.setFont(labelFont);
        painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter
                          | Qt::TextShowMnemonic, text());
    }

private:
    bool _hovered = false;
};

} // namespace

PostAttachmentList::PostAttachmentList (AttachmentService& attachments, QWidget *parent)
:QWidget(parent)
,attachments (attachments)
,ui (new Ui::PostAttachmentList)
{
    ui->setupUi(this);
    ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
    ui->listWidget->viewport()->setAutoFillBackground(false);
    ui->listWidget->viewport()->installEventFilter(this);
    // QListView spacing also adds a gutter before the first and after the last
    // item. Keep it compact; the previous 10px produced an empty bottom strip.
    ui->listWidget->setSpacing(4);
    ui->listWidget->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui->listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    const auto reflow = [this](const QVariant&) {
        refreshItemSizeHints();
        updateDimensions();
    };
    connect(MLOptions::instance()->optionObject<int>(DOWNLOAD_IMAGE_MAX_WIDTH, DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT),
            &MLOptionObject::changed, this, reflow);
    connect(MLOptions::instance()->optionObject<int>(DOWNLOAD_IMAGE_MAX_HEIGHT, DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT),
            &MLOptionObject::changed, this, reflow);

    // PostWidget creates the list before it enumerates its files. Keep the
    // shell out of layout geometry until addFile() finds at least one file that
    // was not claimed by a Markdown image in the message body.
    setVisible(false);


}

PostAttachmentList::~PostAttachmentList()
{
    delete ui;
}

void PostAttachmentList::setFiles(
    const std::list<BackendFile>& files, const QString& authorName, bool showImagePreviews)
{
    _imagePreviewsVisible = showImagePreviews;
    _filesInitialized = true;
    _uploadBadges.clear();
    ui->listWidget->clear();
    if (_expandButton) {
        ui->verticalLayout->removeWidget(_expandButton);
        delete _expandButton;
        _expandButton = nullptr;
    }

    // The original message text may already render some attached images.
    // Those do not need duplicate file cards in its attachment section.
    QVector<const BackendFile*> visibleFiles;
    PostWidget* postWidget = nullptr;
    for (auto* ancestor = parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
        if ((postWidget = qobject_cast<PostWidget*>(ancestor)))
            break;
    }
    if (postWidget)
        postWidget->prepareInlineAttachmentContext(showImagePreviews);
    for (const BackendFile& file : files) {
        if (!postWidget || !postWidget->isAttachmentRenderedInline(file.id)) {
            visibleFiles.push_back(&file);
        }
    }
    const auto addUploadBadge = [this](QWidget* card, const BackendFile& file, bool centered) {
        if (!AttachmentService::isLocalOnlyFileId(file.id))
            return;
        auto* badge = new UploadBadge(card, centered);
        _uploadBadges.insert(file.id, badge);
        badge->setStatus(_uploadLabels.value(file.id));
    };
    const bool multipleImages = std::count_if(visibleFiles.cbegin(), visibleFiles.cend(), isImage) > 1;
    const bool useGrid = showImagePreviews && multipleImages;
    _compact = !multipleImages && files.size() > 3;
    _expanded = false;
    ui->listWidget->setSpacing(_compact ? 0 : 4);
    setVisible(!visibleFiles.isEmpty());
    ui->listWidget->setVisible(!visibleFiles.isEmpty());

    for (int index = 0; index < visibleFiles.size(); ++index) {
        const BackendFile* file = visibleFiles[index];
        auto* item = new QListWidgetItem();
        QWidget* fileWidget = nullptr;
        if (useGrid && isImage(file)) {
            auto* grid = new ImageAttachmentGrid(this);
            grid->setObjectName(QStringLiteral("attachmentImageGrid"));
            // Group only consecutive images so mixed attachments retain order.
            do {
                auto* image = new AttachedImageFile(
                    attachments, *visibleFiles[index], authorName, grid);
                grid->addImage(image);
                addUploadBadge(image, *visibleFiles[index], true);
                connect(image, &AttachedImageFile::dimensionsChanged, this, [this] {
                    refreshItemSizeHints();
                    updateDimensions();
                });
                ++index;
            } while (index < visibleFiles.size() && isImage(visibleFiles[index]));
            --index;
            fileWidget = grid;
        } else if (_compact || (!showImagePreviews && (isImage(file) || file->mediaKind() != BackendFile::MediaKind::None))) {
            // Images/video are represented by their real file metadata;
            // never request image thumbnails or create media previews.
            fileWidget = new CompactAttachmentRow(attachments, *file, this);
        } else {
#if BUILD_MULTIMEDIA
            if (const auto kind = file->mediaKind();
                kind != BackendFile::MediaKind::None) {
                auto* mediaWidget = new AttachedVideoFile(
                    attachments, *file, kind == BackendFile::MediaKind::Audio, this);
                fileWidget = mediaWidget;
                connect(mediaWidget, &AttachedVideoFile::dimensionsChanged,
                        this, [this] {
                    refreshItemSizeHints();
                    updateDimensions();
                });
            } else
#endif
            if (!file->mimeType.startsWith("image")) {
                auto* binaryWidget = new AttachedBinaryFile(attachments, *file, this);
                fileWidget = binaryWidget;
                connect(binaryWidget, &AttachedBinaryFile::dimensionsChanged,
                        this, [this] {
                    refreshItemSizeHints();
                    updateDimensions();
                });
            } else {
                auto* imageWidget = new AttachedImageFile(
                    attachments, *file, authorName, this);
                fileWidget = imageWidget;
                connect(imageWidget, &AttachedImageFile::dimensionsChanged,
                        this, [this] {
                    refreshItemSizeHints();
                    updateDimensions();
                });
            }
        }

        if (!dynamic_cast<ImageAttachmentGrid*>(fileWidget))
            addUploadBadge(fileWidget, *file, showImagePreviews && !_compact
                && (isImage(file) || file->mediaKind() == BackendFile::MediaKind::Video));
        ui->listWidget->addItem(item);
        ui->listWidget->setItemWidget(item, fileWidget);
        if (_compact && ui->listWidget->count() > 3) {
            item->setHidden(true);
        }
    }

    if (_compact && ui->listWidget->count() > 3) {
        _expandButton = new AttachmentExpandLink(this);
        _expandButton->setObjectName(QStringLiteral("attachmentShowMore"));
        _expandButton->setAutoRaise(true);
        _expandButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        _expandButton->setFocusPolicy(Qt::StrongFocus);
        _expandButton->setCursor(Qt::PointingHandCursor);
        ui->verticalLayout->addWidget(_expandButton, 0, Qt::AlignLeft);
        connect(_expandButton, &QToolButton::clicked,
                this, [this] { setExpanded(!_expanded); });
        updateExpandLink();
    }

    refreshItemSizeHints();
    updateDimensions();
}

void PostAttachmentList::setUploadLabels(const QHash<QString, QString>& labels)
{
    _uploadLabels = labels;
    for (auto it = _uploadBadges.cbegin(); it != _uploadBadges.cend(); ++it)
        static_cast<UploadBadge*>(it.value())->setStatus(labels.value(it.key()));
}

void PostAttachmentList::setExpanded(bool expanded)
{
    if (!_compact || _expanded == expanded) {
        return;
    }
    _expanded = expanded;
    for (int index = 3; index < ui->listWidget->count(); ++index) {
        ui->listWidget->item(index)->setHidden(!expanded);
    }
    updateExpandLink();
    refreshItemSizeHints();
    updateDimensions();
}

void PostAttachmentList::updateExpandLink()
{
    if (!_expandButton) {
        return;
    }
    _expandButton->setText(_expanded ? tr("Show less")
        : tr("Show more… (%1)").arg(ui->listWidget->count() - 3));
    _expandButton->updateGeometry();
}

void PostAttachmentList::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!event || event->type() != QEvent::FontChange) {
        return;
    }

    // Font propagation reaches the item widgets after their parent chain.
    // Recompute on the next event turn so every child has its new metrics.
    QTimer::singleShot(0, this, [this] {
        refreshItemSizeHints();
        updateDimensions();
    });
}

bool PostAttachmentList::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == ui->listWidget->viewport() && event
        && event->type() == QEvent::Resize) {
        const int width = ui->listWidget->viewport()->width();
        if (width != _lastMeasuredViewportWidth) {
            _lastMeasuredViewportWidth = width;
            // Let the QListWidget viewport finish its resize before computing
            // the height-for-width of wrapping attachment text.
            QTimer::singleShot(0, this, [this] {
                refreshItemSizeHints();
                updateDimensions();
            });
        }
    }
    return QWidget::eventFilter(watched, event);
}

void PostAttachmentList::refreshItemSizeHints()
{
    const int availableWidth = std::max(1, ui->listWidget->viewport()->width()
                                             - 2 * ui->listWidget->spacing());
    bool changed = false;
    for (int i = 0; i < ui->listWidget->count(); ++i) {
        QListWidgetItem* item = ui->listWidget->item(i);
        QWidget* widget = item ? ui->listWidget->itemWidget(item) : nullptr;
        if (!item || !widget) {
            continue;
        }

        QSize size;
        if (auto* grid = dynamic_cast<ImageAttachmentGrid*>(widget)) {
            size = grid->reflow(availableWidth);
        } else if (_compact || dynamic_cast<CompactAttachmentRow*>(widget)) {
            size = QSize(availableWidth, widget->sizeHint().height());
        } else if (auto* image = qobject_cast<AttachedImageFile*>(widget)) {
            image->setAvailableWidth(availableWidth);
            size = image->sizeHint().expandedTo(image->minimumSizeHint());
        } else if (qobject_cast<AttachedBinaryFile*>(widget)) {
            // QListWidgetItem caches a size hint, while wrapping QLabel has
            // height-for-width. A height calculated before the post grows
            // would otherwise keep phantom lines and a blank bottom strip.
            int height = -1;
            if (QLayout* content = widget->layout()) {
                if (content->hasHeightForWidth()) {
                    height = content->heightForWidth(availableWidth);
                }
            }
            if (height < 0) {
                height = widget->sizeHint().height();
            }
            size = QSize(availableWidth, std::max(height, widget->minimumHeight()));
        }
#if BUILD_MULTIMEDIA
        else if (auto* media = qobject_cast<AttachedVideoFile*>(widget)) {
            // Match the decoded video aspect ratio, subject to the actual
            // viewport width and enough room for its transport controls.
            // This also handles resizing an already-playing chat without
            // bouncing through delayed size-fixup timers.
            media->setAvailableWidth(availableWidth);
            if (QLayout* content = widget->layout()) {
                content->activate();
            }
            const QSize hint =
                widget->sizeHint().expandedTo(widget->minimumSizeHint());
            size = QSize(std::min(availableWidth, hint.width()), hint.height());
        }
#endif
        else {
            widget->adjustSize();
            size = widget->sizeHint().expandedTo(widget->minimumSizeHint());
        }
        if (item->sizeHint() != size) {
            item->setSizeHint(size);
            changed = true;
        }
    }
    if (changed) {
        // Update QListView row geometry before notifying the enclosing
        // PostWidget; it must observe the newly expanded player row.
        ui->listWidget->doItemsLayout();
    }
}

int PostAttachmentList::bubbleWidthHint(int availableWidth) const
{
    const int gutter = 2 * (ui->listWidget->spacing() + ui->listWidget->frameWidth());
    const int contentWidth = std::max(1, availableWidth - gutter);
    int natural = 0;
    for (int i = 0; i < ui->listWidget->count(); ++i) {
        const auto* item = ui->listWidget->item(i);
        if (!item || item->isHidden()) continue;
        const auto* widget = ui->listWidget->itemWidget(item);
        if (const auto* image = qobject_cast<const AttachedImageFile*>(widget))
            natural = std::max(natural, image->previewWidthHint(contentWidth));
        else if (const auto* grid = dynamic_cast<const ImageAttachmentGrid*>(widget))
            natural = std::max(natural, grid->geometryForWidth(contentWidth).size.width());
        else
            return availableWidth; // Wrapping file cards and players need the reading width.
    }
    return natural > 0 ? std::min(availableWidth, natural + gutter) : 0;
}

void PostAttachmentList::updateDimensions()
{
    const QSize listSize = ui->listWidget->sizeHint().expandedTo(QSize(1, 1));
    // The surrounding post layout owns horizontal geometry. Only the
    // attachments' content height is intrinsic; fixed width truncated paths.
    ui->listWidget->setFixedHeight(listSize.height());
    ui->listWidget->setMinimumWidth(0);
    setMinimumWidth(0);
    updateGeometry();
    emit dimensionsChanged();
}

} /* namespace Mattermost */
