// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include "SettingsForm.h"
#include "ui/ReorderVisuals.h"
#include "ui/ReorderScroll.h"
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeWidget>

namespace SettingsForm {

// Empty blocks are visual dividers. Tied categories keep their descriptor order.
class RankedList final : public QTreeWidget
{
    // Draw grips using the current palette, including selected and inactive rows.
    class Delegate final : public QStyledItemDelegate {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        QPersistentModelIndex source;
        QHash<QPersistentModelIndex, QMargins> gaps;

        bool suppressed(const QModelIndex& index) const
        {
            return source.isValid() && (source == index || source == index.parent());
        }

        void setGap(const QModelIndex& index, int before, int after)
        {
            if (before || after) gaps.insert(index, QMargins(0, before, 0, after));
            else gaps.remove(index);
            emit sizeHintChanged(index);
        }

        QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
        {
            auto size = QStyledItemDelegate::sizeHint(option, index);
            const int height = option.fontMetrics.height();
            const auto gap = gaps.isEmpty() ? QMargins() : gaps.value(index);
            const int content = index.parent().isValid() ? height + 4 : qMax(14, height);
            size.setHeight((suppressed(index) ? 0 : content) + gap.top() + gap.bottom());
            return size;
        }

        void paint(QPainter* painter, const QStyleOptionViewItem& original, const QModelIndex& index) const override
        {
            if (suppressed(index)) return;
            auto option = original;
            if (!gaps.isEmpty()) option.rect = option.rect.marginsRemoved(gaps.value(index));
            auto style = option;
            const bool heading = !index.parent().isValid();
            const bool selected = option.state.testFlag(QStyle::State_Selected);
            const auto& colors = option.palette;
            const int grip = option.fontMetrics.height();
            const bool divider = heading && !index.data(Qt::UserRole).isValid();
            if (selected || (heading && !divider))
                painter->fillRect(option.rect, selected ? colors.highlight() : colors.alternateBase());
            const auto row = QStyle::visualRect(option.direction, option.rect,
                option.rect.adjusted(heading ? 0 : grip, 0, 0, 0));
            if (!heading) {
                style.rect = QStyle::visualRect(option.direction, row, row.adjusted(grip, 0, 0, 0));
                QStyledItemDelegate::paint(painter, style, index);
            }
            painter->save();
            const auto center = QStyle::alignedRect(option.direction, Qt::AlignLeading | Qt::AlignVCenter,
                                                    QSize(grip, grip), row).center();
            auto color = selected ? colors.highlightedText().color() : colors.text().color();
            color.setAlphaF(0.45f);
            if (!heading || divider) {
                const int dot = qMax(1, grip / 9);
                for (int x : {-1, 1})
                    for (int y : {-2, 0, 2})
                        painter->fillRect(center.x() + x * dot, center.y() + y * dot, dot, dot, color);
            }
            if (divider) {
                const auto line = QStyle::visualRect(option.direction, row, row.adjusted(grip + 4, 0, -4, 0));
                painter->fillRect(line.left(), center.y(), line.width(), 2,
                                  selected ? colors.highlightedText() : colors.highlight());
            } else if (heading) {
                const int width = grip * 2;
                for (int offset : {-2, 2})
                    painter->fillRect(row.center().x() - width / 2, center.y() + offset, width, 1, color);
            }
            painter->restore();
        }
    };

    using Blocks = QVector<QStringList>;
    Form& form;
    QHash<QString, QVariantMap> fields;
    QVariantMap defaults;
    Blocks blocks;
    QString dividerKey;
    int restoreDivider = -1;
    Delegate* delegate;
    Mattermost::ReorderVisuals visuals;
    QString orderKey;
    QVector<QRect> bounds;
    int extent = 0;
    int startOffset = 0;
    QTimer edgeScroll;
    QPoint press, pointer;
    bool armed = false;

    QString keyOf(QTreeWidgetItem* item) const
    {
        return item ? item->data(0, Qt::UserRole).toString() : QString();
    }

    void sync()
    {
        const auto positions = form.pairedRows();
        QMap<int, QString> sorted;
        for (auto it = fields.cbegin(); it != fields.cend(); ++it)
            sorted.insert(positions.value(it.key()).toMap().value("position").toInt(), it.key());

        Blocks next;
        const int mask = positions.value(sorted.first()).toMap().value("dividerMask", -1).toInt();
        int previousRank = 0;
        int groups = 0;
        for (const auto& key : sorted) {
            const auto row = positions.value(key).toMap();
            const bool legacyBoundary = row.value("separator").toBool();
            if (!groups || legacyBoundary || previousRank != row.value("rank").toInt()) {
                if (groups && (mask < 0 ? legacyBoundary : (mask & (1 << (groups - 1))) != 0))
                    next.append(QStringList{});
                next.append(QStringList{});
                ++groups;
            }
            next.last().append(key);
            previousRank = row.value("rank").toInt();
        }
        if (blocks == next) return;

        const auto key = keyOf(currentItem());
        const bool child = currentItem() && currentItem()->parent();
        const int scroll = verticalScrollBar()->value();
        QTreeWidgetItem* restore = nullptr;
        cancelDrag();
        clear();
        blocks = next;
        for (const auto& keys : blocks) {
            auto* header = new QTreeWidgetItem(this);
            if (keys.isEmpty()) {
                header->setText(0, QCoreApplication::translate("SettingsForm", "Divider"));
                header->setToolTip(0, header->text(0));
                continue;
            }
            header->setText(0, QCoreApplication::translate("SettingsForm", "Move group"));
            header->setToolTip(0, header->text(0));
            header->setData(0, Qt::UserRole, keys.first());
            for (const auto& id : keys) {
                auto* row = new QTreeWidgetItem(header);
                row->setText(0, fields[id].value("title").toString());
                row->setToolTip(0, row->text(0));
                row->setData(0, Qt::UserRole, id);
                if (id == key) restore = child ? row : header;
            }
            header->setExpanded(true);
        }
        if (restoreDivider >= 0) restore = topLevelItem(restoreDivider);
        if (restore) setCurrentItem(restore);
        verticalScrollBar()->setValue(scroll);
    }

    void stage(const QVariantMap& changes)
    {
        if (form.setValues(changes)) {
            form.sortPairedRows();
            if (currentItem()) scrollToItem(currentItem());
        }
    }

    QString categoryOrder(const Blocks& next) const
    {
        QStringList keys;
        for (const auto& group : next) keys.append(group);
        return keys.join(QLatin1Char(','));
    }

    // Lines occupy gaps, never ranks. Dropping the last category out of a
    // section can expose adjacent lines or an outer edge; omit those gaps.
    void save(const Blocks& next, int focus = -1)
    {
        Blocks groups = next;
        groups.removeAll(QStringList{});
        Blocks old = blocks;
        old.removeAll(QStringList{});
        int mask = 0;
        int count = 0;
        for (const auto& block : next) {
            if (!block.isEmpty()) ++count;
            else if (count && count < groups.size()) mask |= 1 << (count - 1);
        }
        QVariantMap changes{{dividerKey, mask}};
        if (groups == old) {
            restoreDivider = focus;
            stage(changes);
            restoreDivider = -1;
            return;
        }
        changes.insert(orderKey, categoryOrder(next));
        const auto values = form.values();
        const auto checkKey = [&](const QString& id) { return fields.value(id).value("checkKey").toString(); };
        // The old checked/unchecked halves form one ordered range. Reuse
        // sparse slots on reorder, including equal numbers in opposite halves.
        const int maximum = fields.value(groups.first().first()).value("maximum").toInt();
        int lower = 1;
        for (int i = int(groups.size()) - 1; i >= 0; --i) {
            const auto& slot = groups.size() == old.size() ? old[i] : groups[i];
            const auto& id = slot.first();
            const int saved = values.value(id).toInt() + (values.value(checkKey(id)).toBool() ? maximum : 0);
            const int rank = qBound(lower, saved, 2 * maximum - i);
            for (const auto& key : groups[i]) {
                changes.insert(key, (rank - 1) % maximum + 1);
                changes.insert(checkKey(key), rank > maximum);
            }
            lower = rank + 1;
        }
        stage(changes);
    }

    int blockOf(QTreeWidgetItem* item) const
    {
        return indexOfTopLevelItem(item->parent() ? item->parent() : item);
    }

    // A gap inserts a complete block. Dropping on a block joins its rank.
    void moveSelection(int target, bool gap, int slot = -1)
    {
        auto* selected = currentItem();
        if (!selected || target < 0 || target > blocks.size()) return;
        const int from = blockOf(selected);
        auto next = blocks;
        if (!gap) {
            if (!selected->parent() || target == next.size() || next[target].isEmpty()) return;
            next[from].removeOne(keyOf(selected));
            next[target].insert(slot < 0 ? int(next[target].size()) : slot, keyOf(selected));
            if (from == target) {
                // A local reorder must preserve even implicit divider settings.
                if (next != blocks) stage({{orderKey, categoryOrder(next)}});
                return;
            }
            if (next[from].isEmpty()) next.removeAt(from);
        } else {
            auto moved = next[from];
            if (selected->parent() && moved.size() > 1) {
                moved = QStringList{keyOf(selected)};
                next[from].removeOne(moved.first());
            } else {
                next.removeAt(from);
                if (target > from) --target;
            }
            next.insert(target, moved);
        }
        if (next == blocks) return;
        if (blocks[from].isEmpty()) {
            if (target == 0 || target + 1 >= next.size()
                || next[target - 1].isEmpty() || next[target + 1].isEmpty()) return;
            save(next, target);
        } else {
            save(next);
        }
    }

    struct Target { int index; bool gap; int slot = -1; };
    QRect blockRect(QTreeWidgetItem* item) const
    {
        auto rect = visualItemRect(item);
        if (item->childCount())
            rect = rect.united(visualItemRect(item->child(item->childCount() - 1)));
        return rect;
    }

    void beginDrag()
    {
        // Hit test in the original content coordinates. Moving a gap under
        // a stationary pointer must never feed back into target selection.
        startOffset = verticalOffset();
        for (int i = 0; i < topLevelItemCount(); ++i)
            bounds.append(blockRect(topLevelItem(i)).translated(0, startOffset));
        auto* source = currentItem();
        const auto rect = blockRect(source);
        extent = rect.height();
        visuals.capture(rect, press);
        delegate->source = indexFromItem(source);
        visuals.open(delegate->source, false, extent, false);
        viewport()->setCursor(Qt::ClosedHandCursor);
    }

    Target locate(const QPoint& point) const
    {
        if (!currentItem()->parent()) {
            // Compare the leading edge with boundaries after taking the source
            // out. A tall group can cross a short neighbour with a short drag.
            const int from = blockOf(currentItem());
            const int probe = Mattermost::ReorderScroll::contentProbe(
                bounds[from].top(), point.y(), press.y(), verticalOffset() - startOffset);
            Mattermost::NearestReorderGap<int> nearest(probe);
            nearest.consider(bounds[from].top(), from);
            int top = bounds.first().top();
            for (int i = 0; i < bounds.size(); ++i) {
                if (i == from) continue;
                const int gap = i < from ? i : i + 1;
                const int boundary = i < from ? top : top + bounds[i].height();
                top += bounds[i].height();
                if (isDivider() && (!gap || gap == bounds.size()
                    || blocks[gap - 1].isEmpty() || blocks[gap].isEmpty())) continue;
                nearest.consider(boundary, gap);
            }
            return {nearest.target(), true};
        }
        const int y = point.y() + verticalOffset();
        int i = 0;
        while (i < bounds.size() && y > bounds[i].bottom()) ++i;
        if (i == bounds.size()) return {i, true};
        const auto& rect = bounds[i];
        const int margin = qMax(4, fontMetrics().height() / 4);
        if (blocks[i].isEmpty()) return {i + int(y > rect.center().y()), true};
        if (y < rect.top() + margin) return {i, true};
        if (y > rect.bottom() - margin) return {i + 1, true};
        // Track the dragged top edge inside its original group. In another
        // group the pointer chooses the nearer side of the hovered row.
        const int count = int(blocks[i].size());
        const int firstTop = rect.bottom() + 1 - count * extent;
        const int sourceIndex = topLevelItem(i)->indexOfChild(currentItem());
        const int probe = sourceIndex < 0 ? y : Mattermost::ReorderScroll::contentProbe(
            firstTop + sourceIndex * extent, point.y(), press.y(), verticalOffset() - startOffset);
        Mattermost::NearestReorderGap<int> nearest(probe);
        const int remaining = count - int(sourceIndex >= 0);
        for (int slot = 0; slot <= remaining; ++slot)
            nearest.consider(firstTop + slot * extent, slot);
        return {i, false, nearest.target()};
    }

    void updateDrag()
    {
        visuals.movePreview(pointer);
        if (!Mattermost::ReorderScroll::edgeStep(pointer, viewport()->size(), 1)) edgeScroll.stop();
        else if (!edgeScroll.isActive()) edgeScroll.start();
        const auto target = locate(pointer);
        auto* anchor = topLevelItem(target.index);
        bool after = false;
        if (!anchor) {
            anchor = topLevelItem(topLevelItemCount() - 1);
            if (anchor->childCount()) anchor = anchor->child(anchor->childCount() - 1);
            after = true;
        } else if (!target.gap) {
            after = true;
            if (target.slot > 0) {
                const int sourceIndex = anchor->indexOfChild(currentItem());
                const int skip = int(sourceIndex >= 0 && sourceIndex < target.slot);
                anchor = anchor->child(target.slot - 1 + skip);
            }
        }
        visuals.open(indexFromItem(anchor), after, extent);
    }

    void cancelDrag()
    {
        armed = false;
        if (bounds.isEmpty()) return;
        edgeScroll.stop();
        bounds.clear();
        visuals.removePreview();
        visuals.clear();
        delegate->source = QPersistentModelIndex();
        doItemsLayout();
        viewport()->update();
        viewport()->setCursor(Qt::OpenHandCursor);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        QTreeWidget::wheelEvent(event);
        if (!bounds.isEmpty()) updateDrag();
    }

    void hideEvent(QHideEvent* event) override
    {
        cancelDrag();
        QTreeWidget::hideEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        cancelDrag();
        QTreeWidget::mousePressEvent(event);
        press = event->pos();
        armed = event->button() == Qt::LeftButton && itemAt(press) && currentItem() == itemAt(press);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!armed || !currentItem() || !(event->buttons() & Qt::LeftButton)) {
            cancelDrag();
            QTreeWidget::mouseMoveEvent(event);
            return;
        }
        pointer = event->pos();
        if (bounds.isEmpty()) {
            if ((pointer - press).manhattanLength() < QApplication::startDragDistance()) return;
            beginDrag();
        }
        updateDrag();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        const bool drop = armed && !bounds.isEmpty() && currentItem()
            && event->button() == Qt::LeftButton && viewport()->rect().contains(event->pos());
        if (drop) {
            const auto target = locate(event->pos());
            cancelDrag();
            moveSelection(target.index, target.gap, target.slot);
            event->accept();
        } else {
            cancelDrag();
            QTreeWidget::mouseReleaseEvent(event);
        }
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (armed) {
            if (event->key() == Qt::Key_Escape) cancelDrag();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Delete && isDivider()) {
            toggleDivider();
            return;
        }
        if (currentItem() && event->modifiers() == Qt::AltModifier
            && (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
            const int step = event->key() == Qt::Key_Up ? -1 : 1;
            int target = blockOf(currentItem()) + step;
            if (currentItem()->parent()) {
                if (target >= 0 && target < blocks.size() && blocks[target].isEmpty()) target += step;
                moveSelection(target, false);
            } else {
                moveSelection(target + int(step > 0), true);
            }
            return;
        }
        QTreeWidget::keyPressEvent(event);
    }

public:
    RankedList(Form& owner, const QVariantList& rows, QWidget* parent)
        : QTreeWidget(parent), form(owner), delegate(new Delegate(this)),
          visuals(*this, [this](const QModelIndex& index, int before, int after) {
              delegate->setGap(index, before, after);
          })
    {
        setObjectName(QStringLiteral("rankedList"));
        setItemDelegate(delegate);
        viewport()->setCursor(Qt::OpenHandCursor);
        setHeaderHidden(true);
        setRootIsDecorated(false);
        setIndentation(0);
        setFrameShape(QFrame::NoFrame);
        setItemsExpandable(false);
        setExpandsOnDoubleClick(false);
        setSelectionMode(SingleSelection);
        setAutoScroll(false);
        edgeScroll.setInterval(70);
        connect(&edgeScroll, &QTimer::timeout, this, [this] {
            if (!currentItem() || !(QApplication::mouseButtons() & Qt::LeftButton)) { cancelDrag(); return; }
            auto* bar = verticalScrollBar();
            const int step = Mattermost::ReorderScroll::edgeStep(pointer, viewport()->size(), bar->singleStep());
            const int previous = bar->value();
            bar->setValue(previous + step);
            if (previous != bar->value()) updateDrag();
        });
        setVerticalScrollMode(ScrollPerPixel);
        setMinimumHeight(fontMetrics().height() * 5);
        dividerKey = rows.first().toMap().value("dividerKey").toString();
        orderKey = rows.first().toMap().value("orderKey").toString();
        QSet<QString> checks{dividerKey, orderKey};
        for (const auto& entry : rows) {
            const auto field = entry.toMap();
            const auto key = field.value("key").toString();
            checks.insert(field.value("checkKey").toString());
            fields.insert(key, field);
            defaults.insert(key, field.value("default"));
        }
        for (const auto& entry : form.fields()) {
            const auto field = entry.toMap();
            const auto key = field.value("key").toString();
            if (checks.contains(key)) defaults.insert(key, field.value("default"));
        }
        connect(&form, &Form::pairedRowsChanged, this, &RankedList::sync);
        sync();
    }

    bool isDivider() const { return currentItem() && keyOf(currentItem()).isEmpty(); }

    int dividerGap() const
    {
        if (isDivider()) return blockOf(currentItem());
        const int start = currentItem() ? blockOf(currentItem()) + 1 : 1;
        for (int i = start; i < blocks.size(); ++i)
            if (!blocks[i].isEmpty() && !blocks[i - 1].isEmpty()) return i;
        for (int i = start - 1; i > 0; --i)
            if (!blocks[i].isEmpty() && !blocks[i - 1].isEmpty()) return i;
        return -1;
    }

    void toggleDivider()
    {
        const int gap = dividerGap();
        if (gap < 0) return;
        auto next = blocks;
        if (isDivider()) next.removeAt(gap);
        else next.insert(gap, QStringList{});
        save(next, gap);
    }

    void separate()
    {
        if (currentItem() && currentItem()->parent())
            moveSelection(blockOf(currentItem()) + 1, true);
    }
    void resetRanks() { stage(defaults); }
};
} // namespace SettingsForm
