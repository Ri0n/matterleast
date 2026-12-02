/**
 * @file ChannelTreeDragVisuals.cpp
 * @brief Animated structural displacement for ChannelTree drag and drop.
 */

#include "ChannelTree.h"

#include <QApplication>
#include <QCursor>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QEasingCurve>
#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QVariantAnimation>
#include <QWheelEvent>

#include "SidebarDragScrollPolicy.h"

namespace Mattermost {
namespace {

constexpr int DragAnimationMs = 160;

void stopAnimation(QVariantAnimation*& animation)
{
    if (!animation) {
        return;
    }
    animation->stop();
    animation->deleteLater();
    animation = nullptr;
}

qreal collapseValue(const QPersistentModelIndex& index)
{
    return index.isValid()
        ? qBound<qreal>(0.0, index.data(SidebarItem::DragCollapseRole).toDouble(), 1.0)
        : 0.0;
}

int gapValue(const QPersistentModelIndex& index, int role)
{
    return index.isValid() ? qMax(0, index.data(role).toInt()) : 0;
}

} // namespace

void ChannelTree::startDrag(Qt::DropActions supportedActions)
{
    if (sidebarDragActive || !(supportedActions & Qt::MoveAction)) {
        return;
    }

    const auto selected = selectedItems();
    SidebarTreeNode* source = selected.size() == 1 ? selected.front() : currentItem();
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
    QRect blockRect = visualItemRect(source);
    if (kind == CategoryItemKind && isNodeExpanded(source)) {
        for (int i = 0; i < source->childCount(); ++i) {
            SidebarTreeNode* child = source->childNode(i);
            if (!child || isNodeHidden(child)) {
                continue;
            }
            const QRect childRect = visualItemRect(child);
            if (childRect.isValid() && childRect.height() > 0) {
                blockRect = blockRect.united(childRect);
            }
        }
    }

    const QPoint cursorInViewport = viewport()->mapFromGlobal(QCursor::pos());
    draggedBlockHotSpotY = blockRect.isValid()
        ? qBound(0, cursorInViewport.y() - blockRect.top(), qMax(0, blockRect.height() - 1))
        : 0;

    const QRect previewRect = blockRect.intersected(viewport()->rect());
    if (previewRect.isValid() && !previewRect.isEmpty()) {
        auto* preview = new QLabel(window());
        preview->setObjectName(QStringLiteral("sidebarDragPreview"));
        preview->setAttribute(Qt::WA_TransparentForMouseEvents);
        preview->setAttribute(Qt::WA_NoMousePropagation);
        preview->setPixmap(viewport()->grab(previewRect));
        preview->setFixedSize(previewRect.size());
        dragPreviewHotSpot = cursorInViewport - previewRect.topLeft();
        dragPreviewHotSpot.setX(qBound(0, dragPreviewHotSpot.x(),
                                     previewRect.width() - 1));
        dragPreviewHotSpot.setY(qBound(0, dragPreviewHotSpot.y(),
                                     previewRect.height() - 1));
        dragPreview = preview;
    }

    sidebarDragActive = true;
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
    if (dragPreview) {
        dragPreview->move(window()->mapFromGlobal(viewport()->mapToGlobal(viewportPos))
                          - dragPreviewHotSpot);
        if (!dragPreview->isVisible()) {
            dragPreview->show();
        }
        dragPreview->raise();
    }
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
    if (dragPreview) {
        delete dragPreview.data();
        dragPreview = nullptr;
    }

    if (commit && viewport()->rect().contains(viewportPos)) {
        // Reuse the established drop validation, animations and server
        // mutations. The event is internal; no native DnD target is involved.
        QMimeData mime;
        QDropEvent drop(QPointF(viewportPos), Qt::MoveAction, &mime,
                        Qt::LeftButton, Qt::NoModifier);
        drop.setDropAction(Qt::MoveAction);
        dropEvent(&drop);
    }
    if (!dragSourceIndexes.isEmpty() || !dragGapIndexes.isEmpty()) {
        resetDragVisuals(false);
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
    updateDragTargetAt(SidebarDragScrollPolicy::clampToViewport(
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
    scrollDuringDrag(SidebarDragScrollPolicy::edgeStep(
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
                    ? SidebarDragScrollPolicy::wheelStep(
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
    restoreSourceDropGap(true);
}

void ChannelTree::ensureDragSourceVisuals(SidebarTreeNode* source)
{
    if (!source) {
        return;
    }
    const QPersistentModelIndex sourceIndex(indexFromItem(source, 0));
    if (!dragSourceIndexes.isEmpty() && dragSourceIndexes.front() == sourceIndex) {
        // A QTreeView relayout must never be able to resurrect the real source
        // underneath the native QDrag pixmap. Keep both suppression mechanisms
        // asserted for every drag-move event.
        for (const QPersistentModelIndex& index : dragSourceIndexes) {
            if (index.isValid()) {
                model()->setData(index, 1.0, SidebarItem::DragCollapseRole);
            }
        }
        setNodeHidden(source, true);
        return;
    }

    resetDragVisuals(false);
    draggedRowExtent = 0;

    auto append = [this](SidebarTreeNode* row) {
        if (!row || isNodeHidden(row)) {
            return;
        }
        const QModelIndex index = indexFromItem(row, 0);
        const QRect rect = visualItemRect(row);
        if (!index.isValid() || !rect.isValid() || rect.height() <= 0) {
            return;
        }
        dragSourceIndexes.push_back(QPersistentModelIndex(index));
        draggedRowExtent += rect.height();
    };

    append(source);
    if (source->data(ItemKindRole).toInt() == CategoryItemKind && isNodeExpanded(source)) {
        for (int i = 0; i < source->childCount(); ++i) {
            append(source->childNode(i));
        }
    }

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

    dragGapIndexes.clear();
    currentDragGapIndex = QPersistentModelIndex();
    currentDragGapAfter = false;
    currentDragGapExtent = 0;
    sourceDragGapIndex = originalAnchor
        ? QPersistentModelIndex(indexFromItem(originalAnchor, 0))
        : QPersistentModelIndex();
    sourceDragGapAfter = originalGapAfter;

    // Hiding removes the source through QTreeView's native row path. Keep an
    // independent delegate-level collapse as well: if the view later treats a
    // hidden row as paintable during its nested drag/layout loop, sizeHint and
    // paint still reduce the real source (and an expanded category subtree) to
    // zero. Only the QDrag pixmap can then represent the dragged block.
    for (const QPersistentModelIndex& index : dragSourceIndexes) {
        if (index.isValid()) {
            model()->setData(index, 1.0, SidebarItem::DragCollapseRole);
        }
    }
    setNodeHidden(source, true);
    if (sourceDragGapIndex.isValid()) {
        model()->setData(sourceDragGapIndex,
                         sourceDragGapAfter ? 0 : draggedRowExtent,
                         SidebarItem::DropGapBeforeRole);
        model()->setData(sourceDragGapIndex,
                         sourceDragGapAfter ? draggedRowExtent : 0,
                         SidebarItem::DropGapAfterRole);
        dragGapIndexes.push_back(sourceDragGapIndex);
        currentDragGapIndex = sourceDragGapIndex;
        currentDragGapAfter = sourceDragGapAfter;
        currentDragGapExtent = draggedRowExtent;
    }
    doItemsLayout();
    viewport()->update();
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
            return sibling;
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
        const QRect categoryRect = visualItemRect(category);
        if (categoryRect.isValid() && categoryRect.height() > 0) {
            extent += categoryRect.height();
        }
        if (isNodeExpanded(category)) {
            for (int i = 0; i < category->childCount(); ++i) {
                SidebarTreeNode* child = category->childNode(i);
                if (!child || isNodeHidden(child)) {
                    continue;
                }
                const QRect childRect = visualItemRect(child);
                if (childRect.isValid() && childRect.height() > 0) {
                    extent += childRect.height();
                }
            }
        }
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

void ChannelTree::animateSourceCollapse(qreal target)
{
    stopAnimation(sourceCollapseAnimation);
    if (dragSourceIndexes.isEmpty()) {
        return;
    }

    QVector<qreal> starts;
    starts.reserve(dragSourceIndexes.size());
    for (const QPersistentModelIndex& index : dragSourceIndexes) {
        starts.push_back(collapseValue(index));
    }

    auto* animation = new QVariantAnimation(this);
    sourceCollapseAnimation = animation;
    animation->setDuration(DragAnimationMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);

    const auto indexes = dragSourceIndexes;
    connect(animation, &QVariantAnimation::valueChanged, this,
            [this, animation, indexes, starts, target](const QVariant& value) {
        if (sourceCollapseAnimation != animation) {
            return;
        }
        const qreal progress = value.toReal();
        for (qsizetype i = 0; i < indexes.size(); ++i) {
            if (!indexes[i].isValid()) {
                continue;
            }
            const qreal current = starts[i] + (target - starts[i]) * progress;
            model()->setData(indexes[i], current, SidebarItem::DragCollapseRole);
        }
        doItemsLayout();
        viewport()->update();
    });
    connect(animation, &QVariantAnimation::finished, this,
            [this, animation, target] {
        if (sourceCollapseAnimation != animation) {
            return;
        }
        sourceCollapseAnimation = nullptr;
        animation->deleteLater();
        if (target <= 0.0) {
            dragSourceIndexes.clear();
            draggedRowExtent = 0;
        }
    });
    animation->start();
}

void ChannelTree::animateDropGap(const QPersistentModelIndex& target,
                                     bool after, int extent)
{
    stopAnimation(dropGapAnimation);
    stopAnimation(sourceCollapseAnimation);

    QVector<QPersistentModelIndex> gapIndexes;
    for (const QPersistentModelIndex& index : dragGapIndexes) {
        if (index.isValid() && !gapIndexes.contains(index)) {
            gapIndexes.push_back(index);
        }
    }
    if (target.isValid() && !gapIndexes.contains(target)) {
        gapIndexes.push_back(target);
    }
    dragGapIndexes = gapIndexes;

    QVector<int> startBefore;
    QVector<int> startAfter;
    startBefore.reserve(gapIndexes.size());
    startAfter.reserve(gapIndexes.size());
    for (const QPersistentModelIndex& index : gapIndexes) {
        startBefore.push_back(gapValue(index, SidebarItem::DropGapBeforeRole));
        startAfter.push_back(gapValue(index, SidebarItem::DropGapAfterRole));
    }

    currentDragGapIndex = target;
    currentDragGapAfter = after;
    currentDragGapExtent = target.isValid() ? qMax(0, extent) : 0;

    if (gapIndexes.isEmpty()) {
        return;
    }

    auto* animation = new QVariantAnimation(this);
    dropGapAnimation = animation;
    animation->setDuration(DragAnimationMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);

    const int wantedExtent = target.isValid() ? qMax(0, extent) : 0;

    connect(animation, &QVariantAnimation::valueChanged, this,
            [this, animation, gapIndexes, startBefore, startAfter,
             target, after, wantedExtent](const QVariant& value) {
        if (dropGapAnimation != animation) {
            return;
        }
        const qreal progress = value.toDouble();

        // The source item is physically hidden from QTreeView layout. Only the
        // old and new insertion gaps need animation now; keep normal
        // dataChanged delivery so the view invalidates cached size hints.
        for (qsizetype i = 0; i < gapIndexes.size(); ++i) {
                if (!gapIndexes[i].isValid()) {
                    continue;
                }
                const bool isTarget = gapIndexes[i] == target;
                const int wantedBefore = isTarget && !after ? wantedExtent : 0;
                const int wantedAfter = isTarget && after ? wantedExtent : 0;
                model()->setData(gapIndexes[i],
                                 qRound(startBefore[i]
                                        + (wantedBefore - startBefore[i]) * progress),
                                 SidebarItem::DropGapBeforeRole);
            model()->setData(gapIndexes[i],
                             qRound(startAfter[i]
                                    + (wantedAfter - startAfter[i]) * progress),
                             SidebarItem::DropGapAfterRole);
        }

        doItemsLayout();
        viewport()->update();
    });

    connect(animation, &QVariantAnimation::finished, this,
            [this, animation, gapIndexes, target] {
        if (dropGapAnimation != animation) {
            return;
        }
        for (const QPersistentModelIndex& index : gapIndexes) {
            if (index.isValid() && index != target) {
                model()->setData(index, 0, SidebarItem::DropGapBeforeRole);
                model()->setData(index, 0, SidebarItem::DropGapAfterRole);
            }
        }
        dropGapAnimation = nullptr;
        animation->deleteLater();
        dragGapIndexes.clear();
        if (target.isValid()) {
            dragGapIndexes.push_back(target);
        } else {
            currentDragGapIndex = QPersistentModelIndex();
            currentDragGapAfter = false;
            currentDragGapExtent = 0;
        }
    });
    animation->start();
}

void ChannelTree::updateDragVisuals(SidebarTreeNode* source,
                                    SidebarTreeNode* gapAnchor,
                                    bool gapAfter)
{
    ensureDragSourceVisuals(source);
    if (!gapAnchor || draggedRowExtent <= 0) {
        clearDropGap(true);
        return;
    }

    const QPersistentModelIndex target(indexFromItem(gapAnchor, 0));
    if (target == currentDragGapIndex
        && gapAfter == currentDragGapAfter
        && draggedRowExtent == currentDragGapExtent) {
        return;
    }
    animateDropGap(target, gapAfter, draggedRowExtent);
}

void ChannelTree::restoreSourceDropGap(bool animate)
{
    if (dragSourceIndexes.isEmpty() || !sourceDragGapIndex.isValid()) {
        return;
    }

    if (currentDragGapIndex == sourceDragGapIndex
        && currentDragGapAfter == sourceDragGapAfter
        && currentDragGapExtent == draggedRowExtent) {
        return;
    }

    if (animate) {
        animateDropGap(sourceDragGapIndex, sourceDragGapAfter, draggedRowExtent);
        return;
    }

    stopAnimation(dropGapAnimation);
    stopAnimation(sourceCollapseAnimation);
    for (const QPersistentModelIndex& index : dragGapIndexes) {
        if (index.isValid()) {
            model()->setData(index, 0, SidebarItem::DropGapBeforeRole);
            model()->setData(index, 0, SidebarItem::DropGapAfterRole);
        }
    }
    dragGapIndexes.clear();
    dragGapIndexes.push_back(sourceDragGapIndex);
    model()->setData(sourceDragGapIndex,
                     sourceDragGapAfter ? 0 : draggedRowExtent,
                     SidebarItem::DropGapBeforeRole);
    model()->setData(sourceDragGapIndex,
                     sourceDragGapAfter ? draggedRowExtent : 0,
                     SidebarItem::DropGapAfterRole);
    currentDragGapIndex = sourceDragGapIndex;
    currentDragGapAfter = sourceDragGapAfter;
    currentDragGapExtent = draggedRowExtent;
    doItemsLayout();
    viewport()->update();
}

void ChannelTree::clearDropGap(bool animate)
{
    if (!dragSourceIndexes.isEmpty()) {
        restoreSourceDropGap(animate);
        return;
    }

    if (dragGapIndexes.isEmpty()) {
        return;
    }
    if (animate) {
        animateDropGap(QPersistentModelIndex(), false, 0);
        return;
    }

    stopAnimation(dropGapAnimation);
    for (const QPersistentModelIndex& index : dragGapIndexes) {
        if (index.isValid()) {
            model()->setData(index, 0, SidebarItem::DropGapBeforeRole);
            model()->setData(index, 0, SidebarItem::DropGapAfterRole);
        }
    }
    dragGapIndexes.clear();
    currentDragGapIndex = QPersistentModelIndex();
    currentDragGapAfter = false;
    currentDragGapExtent = 0;
}

void ChannelTree::resetDragVisuals(bool animate)
{
    if (animate) {
        restoreSourceDropGap(true);
        return;
    }

    stopAnimation(dropGapAnimation);
    stopAnimation(sourceCollapseAnimation);
    for (const QPersistentModelIndex& index : dragGapIndexes) {
        if (index.isValid()) {
            model()->setData(index, 0, SidebarItem::DropGapBeforeRole);
            model()->setData(index, 0, SidebarItem::DropGapAfterRole);
        }
    }
    for (const QPersistentModelIndex& index : dragSourceIndexes) {
        if (index.isValid()) {
            model()->setData(index, 0.0, SidebarItem::DragCollapseRole);
        }
    }
    if (!dragSourceIndexes.isEmpty() && dragSourceIndexes.front().isValid()) {
        if (SidebarTreeNode* source = itemFromIndex(dragSourceIndexes.front())) {
            setNodeHidden(source, false);
        }
    }
    dragGapIndexes.clear();
    currentDragGapIndex = QPersistentModelIndex();
    sourceDragGapIndex = QPersistentModelIndex();
    currentDragGapAfter = false;
    sourceDragGapAfter = false;
    currentDragGapExtent = 0;
    dragSourceIndexes.clear();
    draggedRowExtent = 0;
    draggedBlockHotSpotY = 0;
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
                return row;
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
                return row;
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
                return row;
            }
        }
    }
    gapAfter = afterTarget;
    return targetCategoryItem;
}

} // namespace Mattermost