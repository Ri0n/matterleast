#include "ChannelTree.h"
#include "ChannelItemDelegate.h"

#include <QAbstractItemModel>
#include <QPainter>
#include <QStyle>
#include <QStyleOption>

namespace Mattermost {

void ChannelTree::drawBranches(QPainter* painter, const QRect& rect,
                               const QModelIndex& index) const
{
    if (!painter || !index.isValid() || !model()->hasChildren(index)) {
        return;
    }

    const auto geometry = _channelDelegate->dragGeometry(index);
    if (geometry.collapse >= 1.0)
        return;
    QRect contentRect = rect;
    contentRect.adjust(0, geometry.before, 0, -geometry.after);
    if (contentRect.height() <= 0) {
        return;
    }

    QStyleOption option;
    option.initFrom(this);

    const int extent = qMin(indentation(), contentRect.height());
    option.rect = QRect(0, 0, extent, extent);
    option.rect.moveCenter(contentRect.center());
    if (layoutDirection() == Qt::LeftToRight) {
        option.rect.moveLeft(contentRect.right() - extent + 1 + 4);
    } else {
        option.rect.moveRight(contentRect.left() + extent - 1 - 4);
    }

    const qreal collapse = geometry.collapse;
    painter->save();
    painter->setOpacity(painter->opacity() * (1.0 - collapse));
    style()->drawPrimitive(isExpanded(index)
                               ? QStyle::PE_IndicatorArrowDown
                               : QStyle::PE_IndicatorArrowRight,
                           &option, painter, this);
    painter->restore();
}

} // namespace Mattermost
