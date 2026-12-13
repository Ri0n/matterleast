/**
 * @file PostAttachmentListWidget.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Jan 21, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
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

#include <algorithm>

#include <QMouseEvent>
#include <QStyledItemDelegate>

#include "PostAttachmentListWidget.h"

namespace Mattermost {
namespace {

// Attachment rows are geometry slots for real child widgets, not visual
// items. In particular the platform style must not paint a hover background
// across the empty space beside a narrow image.
class AttachmentSlotDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter*, const QStyleOptionViewItem&, const QModelIndex&) const override {}
};

} // namespace

PostAttachmentListWidget::PostAttachmentListWidget(QWidget* parent)
    : QListWidget(parent)
{
    setItemDelegate(new AttachmentSlotDelegate(this));
    setSelectionMode(QAbstractItemView::NoSelection);
}

QSize PostAttachmentListWidget::sizeHint () const
{
    int width = 0;
    int height = 0;
    int visibleItems = 0;

    for (int i = 0; i < count(); ++i) {
        const QListWidgetItem* listItem = item(i);
        if (!listItem || listItem->isHidden()) {
            continue;
        }
        const QSize itemSize = listItem->sizeHint();
        width = std::max(width, itemSize.width());
        height += itemSize.height();
        ++visibleItems;
    }

    // QListView::spacing() is layout spacing around the items, not only the
    // gap between adjacent rows. The first item starts one spacing unit from
    // the top/left edge and the last item needs the same room on the
    // bottom/right edge. Omitting those outer gaps makes the viewport clip
    // exactly spacing() pixels from the right and bottom of an image preview.
    if (visibleItems > 0) {
        width += 2 * spacing();
        height += spacing() * (visibleItems + 1);
    }

    const int frame = 2 * frameWidth();
    return QSize(width + frame, height + frame);
}

void PostAttachmentListWidget::mousePressEvent (QMouseEvent* event)
{
    event->ignore();
}

void PostAttachmentListWidget::mouseMoveEvent (QMouseEvent* event)
{
    event->ignore();
}

void PostAttachmentListWidget::mouseReleaseEvent (QMouseEvent* event)
{
    event->ignore();
}

void PostAttachmentListWidget::mouseDoubleClickEvent (QMouseEvent* event)
{
    event->ignore();
}

} /* namespace Mattermost */
