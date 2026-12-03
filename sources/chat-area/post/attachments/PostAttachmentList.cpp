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
#include "chat-area/post/PostWidget.h"

namespace Mattermost {

namespace {

#if BUILD_MULTIMEDIA
enum class MediaKind { None, Video, Audio };

MediaKind mediaKind(const BackendFile& file)
{
    if (file.mimeType.startsWith(QLatin1String("audio/"), Qt::CaseInsensitive)) {
        return MediaKind::Audio;
    }
    if (file.mimeType.startsWith(QLatin1String("video/"), Qt::CaseInsensitive)) {
        return MediaKind::Video;
    }
    const QString name = file.name.toLower();
    for (const auto* extension : {".mp4", ".mov", ".m4v", ".mkv", ".webm", ".avi"}) {
        if (name.endsWith(QLatin1String(extension))) return MediaKind::Video;
    }
    for (const auto* extension : {".mp3", ".m4a", ".wav", ".flac",
                                  ".ogg", ".oga", ".opus", ".aac"}) {
        if (name.endsWith(QLatin1String(extension))) return MediaKind::Audio;
    }
    return MediaKind::None;
}
#endif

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

    // PostWidget creates the list before it enumerates its files. Keep the
    // shell out of layout geometry until addFile() finds at least one file that
    // was not claimed by a Markdown image in the message body.
    setVisible(false);

    if (auto* postWidget = qobject_cast<PostWidget*>(parent)) {
        postWidget->prepareInlineAttachmentContext();
    }
}

PostAttachmentList::~PostAttachmentList()
{
    delete ui;
}

void PostAttachmentList::setFiles(
    const std::list<BackendFile>& files, const QString& authorName)
{
    ui->listWidget->clear();
    if (_expandButton) {
        ui->verticalLayout->removeWidget(_expandButton);
        delete _expandButton;
        _expandButton = nullptr;
    }

    // The original message text may already render some attached images.
    // Those do not need duplicate file cards in its attachment section.
    QVector<const BackendFile*> visibleFiles;
    auto* postWidget = qobject_cast<PostWidget*>(parentWidget());
    for (const BackendFile& file : files) {
        if (!postWidget || !postWidget->isAttachmentRenderedInline(file.id)) {
            visibleFiles.push_back(&file);
        }
    }
    _compact = files.size() > 3;
    _expanded = false;
    ui->listWidget->setSpacing(_compact ? 0 : 4);
    setVisible(!visibleFiles.isEmpty());

    for (const BackendFile* file : visibleFiles) {
        auto* item = new QListWidgetItem();
        QWidget* fileWidget = nullptr;
        if (_compact) {
            // Images/video are represented by their real file metadata;
            // never request image thumbnails or create media previews.
            fileWidget = new CompactAttachmentRow(attachments, *file, this);
        } else {
#if BUILD_MULTIMEDIA
            if (const MediaKind kind = mediaKind(*file);
                kind != MediaKind::None) {
                auto* mediaWidget = new AttachedVideoFile(
                    attachments, *file, kind == MediaKind::Audio, this);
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
                        this, [this, item, fileWidget] {
                    item->setSizeHint(fileWidget->size());
                    updateDimensions();
                });
            }
        }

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
        if (_compact) {
            size = QSize(availableWidth, widget->sizeHint().height());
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
