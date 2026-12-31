/**
 * @file ChannelTreeDragVisuals.cpp
 * @brief Animated structural displacement for ChannelTree drag and drop.
 */

#include "ChannelTree.h"
#include "ChannelItemDelegate.h"

#include <QApplication>
#include <QCursor>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTimer>
#include <QWheelEvent>

#include "ui/ReorderScroll.h"

namespace Mattermost {
namespace {

template<class Visit>
void visitBlock(const ChannelTree& tree, SidebarTreeNode* row, const Visit& visit)
{
    if (!row || tree.isNodeHidden(row)) return;
    visit(row);
    if (row->childCount() && tree.isNodeExpanded(row))
        for (int i = 0; i < row->childCount(); ++i)
            visitBlock(tree, row->childNode(i), visit);
}

SidebarTreeNode* blockEnd(const ChannelTree& tree, SidebarTreeNode* row)
{
    return row->childCount() && tree.isNodeExpanded(row)
        ? row->childNode(row->childCount() - 1) : row;
}

} // namespace

void ChannelTree::startDrag(Qt::DropActions supportedActions)
{
    if (sidebarDragActive || !(supportedActions & Qt::MoveAction)) {
        return;
    }

    const auto selected = selectedItems();
    SidebarTreeNode* source = categoryPress.isValid() ? itemFromIndex(categoryPress)
        : selected.size() == 1 ? selected.front() : currentItem();
    if (!source) {
        return;
    }
    const int kind = source->data(ItemKindRole).toInt();
    if (kind != ChannelItemKind && kind != CategoryItemKind) {
        return;
    }
    const QModelIndex sourceIndex = indexFromItem(source, 0);
    if (!sourceIndex.isValid()) {
        return;
    }

    // This reorder stays inside one sidebar: native QDrag::exec() needlessly
    // takes over mouse input, swallowing wheel events on several platforms and
    // turning the cursor into "no drop" when it enters the header above us.
    // Keep the drag in the ordinary Qt mouse event loop instead.
    QRect blockRect;
    visitBlock(*this, source, [&](SidebarTreeNode* row) {
        blockRect = blockRect.united(visualItemRect(row));
    });

    const QPoint cursorInViewport = viewport()->mapFromGlobal(QCursor::pos());
    dragVisuals.capture(blockRect, cursorInViewport);

    sidebarDragActive = true;
    categoryPress = QModelIndex();
    dragViewportScrollPixels = 0;
    ensureDragSourceVisuals(source);
    dragStartPointerY = cursorInViewport.y();

    // Half the old polling frequency, with 1-2 scrollbar steps rather than
    // up to four. Scrolling still continues with a stationary pointer.
    dragScrollTimer = new QTimer(this);
    dragScrollTimer->setInterval(70);
    connect(dragScrollTimer, &QTimer::timeout,
            this, &ChannelTree::tickDragAutoScroll);
    qApp->installEventFilter(this);
    dragScrollTimer->start();
    updateInternalDragPointer(cursorInViewport);
}

void ChannelTree::updateInternalDragPointer(const QPoint& viewportPos)
{
    if (!sidebarDragActive) {
        return;
    }
    dragVisuals.movePreview(viewportPos);
    // While outside, continue scrolling, but do not advertise an invalid drop
    // or select the header/search control as a target.
    if (viewport()->rect().contains(viewportPos)) {
        updateDragTargetAt(viewportPos);
    }
}

void ChannelTree::finishInternalDrag(const QPoint& viewportPos, bool commit)
{
    if (!sidebarDragActive) {
        return;
    }

    // Clearing the animated insertion gap, unhiding the source, and applying
    // the deferred category/channel reorder all relayout SidebarTreeView. Qt may
    // scroll back to the still-current source row during those updates. The
    // viewport reached by dragging/wheeling is the user's intended position.
    const int viewportScroll = verticalScrollBar()->value();

    if (dragScrollTimer) {
        dragScrollTimer->stop();
        dragScrollTimer->deleteLater();
        dragScrollTimer = nullptr;
    }
    qApp->removeEventFilter(this);
    dragVisuals.removePreview();

    if (commit && viewport()->rect().contains(viewportPos)) {
        // Reuse the established drop validation, animations and server
        // mutations. The event is internal; no native DnD target is involved.
        QMimeData mime;
        QDropEvent drop(QPointF(viewportPos), Qt::MoveAction, &mime,
                        Qt::LeftButton, Qt::NoModifier);
        drop.setDropAction(Qt::MoveAction);
        dropEvent(&drop);
    }
    if (!dragSourceIndexes.isEmpty()) {
        resetDragVisuals();
    }
    sidebarDragActive = false;
    dragViewportScrollPixels = 0;
    setState(QAbstractItemView::NoState);
    flushDeferredSidebarReconciles();

    // Apply the layout now rather than restoring against drag-only gap
    // geometry. A further layout can be queued by the view/model, so restore
    // once more in the next event-loop turn. Never scroll to the source item.
    doItemsLayout();
    verticalScrollBar()->setValue(viewportScroll);
    QTimer::singleShot(0, this, [this, viewportScroll] {
        doItemsLayout();
        verticalScrollBar()->setValue(viewportScroll);
    });
}

void ChannelTree::scrollDuringDrag(int scrollUnits, const QPoint& viewportPos)
{
    if (!sidebarDragActive || scrollUnits == 0) {
        return;
    }

    QScrollBar* scroll = verticalScrollBar();
    if (!scroll || scroll->minimum() == scroll->maximum()) {
        return;
    }

    const int previousOffset = verticalOffset();
    scroll->setValue(qBound(scroll->minimum(), scroll->value() + scrollUnits,
                            scroll->maximum()));
    const int offsetChange = verticalOffset() - previousOffset;
    if (!offsetChange) {
        return;
    }

    // The category drop probe is in logical content pixels (not scrollbar
    // items). A stationary cursor must therefore keep advancing past
    // off-screen categories as the tree scrolls underneath it.
    dragViewportScrollPixels += offsetChange;
    updateDragTargetAt(ReorderScroll::clampToViewport(
        viewportPos, viewport()->size()));
}

void ChannelTree::tickDragAutoScroll()
{
    if (!sidebarDragActive) {
        return;
    }
    QScrollBar* scroll = verticalScrollBar();
    if (!scroll) {
        return;
    }
    const QPoint pointer = viewport()->mapFromGlobal(QCursor::pos());
    scrollDuringDrag(ReorderScroll::edgeStep(
        pointer, viewport()->size(), scroll->singleStep()), pointer);
}

bool ChannelTree::eventFilter(QObject* watched, QEvent* event)
{
    if (sidebarDragActive) {
        if (event->type() == QEvent::MouseMove
            || event->type() == QEvent::MouseButtonRelease) {
            auto* mouse = static_cast<QMouseEvent*>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QPoint global = mouse->globalPosition().toPoint();
#else
            const QPoint global = mouse->screenPos().toPoint();
#endif
            const QPoint pointer = viewport()->mapFromGlobal(global);
            if (event->type() == QEvent::MouseButtonRelease
                && mouse->button() == Qt::LeftButton) {
                finishInternalDrag(pointer, true);
                event->accept();
                return true;
            }
            if (event->type() == QEvent::MouseMove) {
                updateInternalDragPointer(pointer);
                event->accept();
                return true;
            }
        }

        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape) {
                finishInternalDrag(QPoint(), false);
                event->accept();
                return true;
            }
        }

        if (event->type() == QEvent::Wheel) {
            auto* wheel = static_cast<QWheelEvent*>(event);
            const QPoint pointer = viewport()->mapFromGlobal(
                wheel->globalPosition().toPoint());
            const QRect active = viewport()->rect().adjusted(-24, -96, 24, 96);
            if (active.contains(pointer)) {
                QScrollBar* scroll = verticalScrollBar();
                const int step = scroll
                    ? ReorderScroll::wheelStep(
                        wheel->pixelDelta(), wheel->angleDelta(),
                        scroll->singleStep(), QApplication::wheelScrollLines())
                    : 0;
                if (step) {
                    scrollDuringDrag(step, pointer);
                    wheel->accept();
                    return true;
                }
            }
        }
    }
    return SidebarTreeView::eventFilter(watched, event);
}

void ChannelTree::dragLeaveEvent(QDragLeaveEvent* event)
{
    SidebarTreeView::dragLeaveEvent(event);
    restoreSourceDropGap();
}

void ChannelTree::ensureDragSourceVisuals(SidebarTreeNode* source)
{
    if (!source) {
        return;
    }
    const QPersistentModelIndex sourceIndex(indexFromItem(source, 0));
    if (!dragSourceIndexes.isEmpty() && dragSourceIndexes.front() == sourceIndex) {
        // A QTreeView relayout must never be able to resurrect the real source
        // underneath the floating preview. Keep both suppression mechanisms
        // asserted for every drag-move event.
        for (const QPersistentModelIndex& index : dragSourceIndexes) {
            if (index.isValid()) {
                _channelDelegate->setDragCollapse(index, 1.0);
            }
        }
        setNodeHidden(source, true);
        return;
    }

    resetDragVisuals();
    draggedRowExtent = 0;

    auto append = [this](SidebarTreeNode* row) {
        const QModelIndex index = indexFromItem(row, 0);
        const QRect rect = visualItemRect(row);
        if (!index.isValid() || !rect.isValid() || rect.height() <= 0) {
            return;
        }
        dragSourceIndexes.push_back(QPersistentModelIndex(index));
        draggedRowExtent += rect.height();
    };

    visitBlock(*this, source, append);

    if (draggedRowExtent <= 0) {
        draggedRowExtent = visualItemRect(source).height();
    }

    SidebarTreeNode* originalAnchor = nullptr;
    bool originalGapAfter = false;
    if (source->data(ItemKindRole).toInt() == CategoryItemKind) {
        prepareCategoryDragBoundaries(source);
        if (const CategoryDragBoundary* boundary =
                nearestCategoryDragBoundary(draggedBlockStartLogicalY)) {
            SidebarTreeNode* category = boundary->targetCategory.isValid()
                ? itemFromIndex(boundary->targetCategory) : nullptr;
            if (category) {
                originalGapAfter = boundary->afterTarget;
                originalAnchor = categoryDropGapAnchor(
                    category, boundary->afterTarget, originalGapAfter);
            }
        }
    } else {
        originalAnchor = sourceDropGapAnchor(source, originalGapAfter);
    }

    sourceDragGapIndex = originalAnchor
        ? QPersistentModelIndex(indexFromItem(originalAnchor, 0))
        : QPersistentModelIndex();
    sourceDragGapAfter = originalGapAfter;

    // Hiding removes the source through QTreeView's native row path. Keep an
    // independent delegate-level collapse as well: if the view later treats a
    // hidden row as paintable during its nested drag/layout loop, sizeHint and
    // paint still reduce the real source (and an expanded category subtree) to
    // zero. Only the floating preview can then represent the dragged block.
    for (const QPersistentModelIndex& index : dragSourceIndexes) {
        if (index.isValid()) {
            _channelDelegate->setDragCollapse(index, 1.0);
        }
    }
    setNodeHidden(source, true);
    if (sourceDragGapIndex.isValid())
        dragVisuals.open(sourceDragGapIndex, sourceDragGapAfter, draggedRowExtent, false);
    else
        doItemsLayout();
}

SidebarTreeNode* ChannelTree::sourceDropGapAnchor(SidebarTreeNode* source,
                                                   bool& gapAfter) const
{
    gapAfter = false;
    if (!source || !source->parentNode()) {
        return nullptr;
    }

    SidebarTreeNode* parent = source->parentNode();
    const int row = parent->indexOfChild(source);
    if (row < 0) {
        return nullptr;
    }

    // The source-removed boundary at its old position is "before next" when a
    // next row exists, otherwise "after previous".  This is the same boundary
    // representation used by AnyKeep's LinearReorderLayout.
    for (int i = row + 1; i < parent->childCount(); ++i) {
        SidebarTreeNode* sibling = parent->childNode(i);
        if (sibling && !isNodeHidden(sibling)) {
            gapAfter = false;
            return sibling;
        }
    }
    for (int i = row - 1; i >= 0; --i) {
        SidebarTreeNode* sibling = parent->childNode(i);
        if (sibling && !isNodeHidden(sibling)) {
            gapAfter = true;
            return threadMode_ ? blockEnd(*this, sibling) : sibling;
        }
    }

    // Single channel in a category: the category header is the remaining
    // boundary and the gap belongs immediately after it.
    gapAfter = true;
    return parent;
}

void ChannelTree::prepareCategoryDragBoundaries(SidebarTreeNode* source)
{
    categoryDragBoundaries.clear();
    draggedBlockStartLogicalY = 0;
    if (!source || !source->parentNode()) {
        return;
    }

    SidebarTreeNode* team = source->parentNode();
    int logicalY = 0;
    QPersistentModelIndex lastCategory;

    auto blockExtent = [this](SidebarTreeNode* category) {
        if (!category) {
            return 0;
        }
        int extent = 0;
        visitBlock(*this, category, [&](SidebarTreeNode* row) {
            extent += qMax(0, visualItemRect(row).height());
        });
        return extent;
    };

    // "before every remaining item, after the final item", exactly matching
    // LinearReorderLayout.boundaries().  The source contributes no extent.
    for (int i = 0; i < team->childCount(); ++i) {
        SidebarTreeNode* category = team->childNode(i);
        if (!category || isNodeHidden(category)
            || category->data(ItemKindRole).toInt() != CategoryItemKind) {
            continue;
        }

        if (category == source) {
            draggedBlockStartLogicalY = logicalY;
            continue;
        }

        CategoryDragBoundary boundary;
        boundary.position = logicalY;
        boundary.targetCategory = QPersistentModelIndex(indexFromItem(category, 0));
        boundary.afterTarget = false;
        categoryDragBoundaries.push_back(boundary);

        logicalY += blockExtent(category);
        lastCategory = boundary.targetCategory;
    }

    if (lastCategory.isValid()) {
        CategoryDragBoundary trailing;
        trailing.position = logicalY;
        trailing.targetCategory = lastCategory;
        trailing.afterTarget = true;
        categoryDragBoundaries.push_back(trailing);
    }
}

const ChannelTree::CategoryDragBoundary*
ChannelTree::nearestCategoryDragBoundary(int probe) const
{
    const CategoryDragBoundary* best = nullptr;
    int bestDistance = 0;
    for (const CategoryDragBoundary& boundary : categoryDragBoundaries) {
        if (!boundary.targetCategory.isValid()) {
            continue;
        }
        const int distance = qAbs(probe - boundary.position);
        if (!best || distance < bestDistance) {
            best = &boundary;
            bestDistance = distance;
        }
    }
    return best;
}

void ChannelTree::updateDragVisuals(SidebarTreeNode* source,
                                    SidebarTreeNode* gapAnchor, bool gapAfter)
{
    ensureDragSourceVisuals(source);
    if (gapAnchor && draggedRowExtent > 0)
        dragVisuals.open(indexFromItem(gapAnchor, 0), gapAfter, draggedRowExtent);
    else
        restoreSourceDropGap();
}

void ChannelTree::restoreSourceDropGap()
{
    if (sourceDragGapIndex.isValid())
        dragVisuals.open(sourceDragGapIndex, sourceDragGapAfter, draggedRowExtent);
}

void ChannelTree::resetDragVisuals()
{
    dragVisuals.clear();
    _channelDelegate->clearDragGeometry();
    if (!dragSourceIndexes.isEmpty() && dragSourceIndexes.front().isValid()) {
        if (SidebarTreeNode* source = itemFromIndex(dragSourceIndexes.front())) {
            setNodeHidden(source, false);
        }
    }
    sourceDragGapIndex = QPersistentModelIndex();
    sourceDragGapAfter = false;
    dragSourceIndexes.clear();
    draggedRowExtent = 0;
    dragStartPointerY = 0;
    draggedBlockStartLogicalY = 0;
    categoryDragBoundaries.clear();
    doItemsLayout();
    viewport()->update();
}

SidebarTreeNode* ChannelTree::channelDropGapAnchor(SidebarTreeNode* source,
                                                   SidebarTreeNode* targetCategoryItem,
                                                   const QString& targetChannelId,
                                                   bool afterTarget,
                                                   bool& gapAfter) const
{
    if (!targetCategoryItem) {
        return nullptr;
    }

    if (!targetChannelId.isEmpty()) {
        for (int i = 0; i < targetCategoryItem->childCount(); ++i) {
            SidebarTreeNode* row = targetCategoryItem->childNode(i);
            if (row && row->data(ItemKindRole).toInt() == ChannelItemKind
                && row->data(ItemIdRole).toString() == targetChannelId) {
                gapAfter = afterTarget;
                return afterTarget ? blockEnd(*this, row) : row;
            }
        }
    }

    // Dropping on a category header means append inside that category. Put the
    // structural opening after its last visible child, not between the header
    // and its children.
    if (isNodeExpanded(targetCategoryItem)) {
        for (int i = targetCategoryItem->childCount() - 1; i >= 0; --i) {
            SidebarTreeNode* row = targetCategoryItem->childNode(i);
            if (row && row != source && !isNodeHidden(row)) {
                gapAfter = true;
                return blockEnd(*this, row);
            }
        }
    }
    gapAfter = true;
    return targetCategoryItem;
}

SidebarTreeNode* ChannelTree::categoryDropGapAnchor(SidebarTreeNode* targetCategoryItem,
                                                    bool afterTarget,
                                                    bool& gapAfter) const
{
    if (!targetCategoryItem) {
        return nullptr;
    }
    if (afterTarget && isNodeExpanded(targetCategoryItem)) {
        for (int i = targetCategoryItem->childCount() - 1; i >= 0; --i) {
            SidebarTreeNode* row = targetCategoryItem->childNode(i);
            if (row && !isNodeHidden(row)) {
                gapAfter = true;
                return blockEnd(*this, row);
            }
        }
    }
    gapAfter = afterTarget;
    return targetCategoryItem;
}

} // namespace Mattermost