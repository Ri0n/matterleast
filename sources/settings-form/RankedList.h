// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include "SettingsForm.h"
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
        QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
        {
            auto size = QStyledItemDelegate::sizeHint(option, index);
            const int height = option.fontMetrics.height();
            size.setHeight(index.parent().isValid() ? height + 4 : qMax(14, height));
            return size;
        }

        void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
        {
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
    QFrame* marker;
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
    void moveSelection(int target, bool gap)
    {
        auto* selected = currentItem();
        if (!selected || target < 0 || target > blocks.size()) return;
        const int from = blockOf(selected);
        auto next = blocks;
        if (!gap) {
            if (!selected->parent() || from == target || target == next.size() || next[target].isEmpty()) return;
            next[target].append(keyOf(selected));
            next[from].removeOne(keyOf(selected));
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

    struct Target { int index; bool gap; };
    Target locate(const QPoint& point)
    {
        auto* hit = itemAt(point);
        const int index = hit ? blockOf(hit) : topLevelItemCount() - 1;
        auto* header = topLevelItem(index);
        const QRect head = visualItemRect(header);
        const auto* last = header->childCount() ? header->child(header->childCount() - 1) : header;
        const int bottom = visualItemRect(last).bottom() + 1;
        const bool gap = !currentItem()->parent() || blocks[index].isEmpty() || !hit
            || point.y() < head.top() + head.height() / 4 || point.y() >= bottom - head.height() / 4;
        const bool movingBlock = !currentItem()->parent() && index != blockOf(currentItem());
        const bool after = movingBlock && hit ? index > blockOf(currentItem())
                                             : gap && point.y() >= (head.top() + bottom) / 2;
        const auto rect = gap ? QRect(0, (after ? bottom : head.top()) - 1, viewport()->width(), 3)
                              : QRect(0, head.top(), viewport()->width(), bottom - head.top());
        marker->setGeometry(rect);
        marker->setFrameShape(gap ? QFrame::NoFrame : QFrame::Box);
        marker->setAutoFillBackground(gap);
        marker->show();
        return {index + int(after), gap};
    }

    void cancelDrag()
    {
        armed = false;
        edgeScroll.stop();
        marker->hide();
        viewport()->setCursor(Qt::OpenHandCursor);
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
        if (marker->isHidden() && (pointer - press).manhattanLength() < QApplication::startDragDistance())
            return;
        viewport()->setCursor(Qt::ClosedHandCursor);
        locate(pointer);
        const int margin = fontMetrics().height();
        if (pointer.y() >= margin && pointer.y() < viewport()->height() - margin) edgeScroll.stop();
        else if (!edgeScroll.isActive()) edgeScroll.start();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        const bool drop = armed && !marker->isHidden() && currentItem()
            && event->button() == Qt::LeftButton && viewport()->rect().contains(event->pos());
        if (drop) {
            const auto target = locate(event->pos());
            cancelDrag();
            moveSelection(target.index, target.gap);
            event->accept();
        } else {
            cancelDrag();
            QTreeWidget::mouseReleaseEvent(event);
        }
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Delete && isDivider()) {
            toggleDivider();
            return;
        }
        if (armed && event->key() == Qt::Key_Escape) {
            cancelDrag();
            event->accept();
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
        : QTreeWidget(parent), form(owner), marker(new QFrame(viewport()))
    {
        setObjectName(QStringLiteral("rankedList"));
        setItemDelegate(new Delegate(this));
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
            if (!(QApplication::mouseButtons() & Qt::LeftButton)) { cancelDrag(); return; }
            const int margin = fontMetrics().height();
            const int step = pointer.y() < margin ? -margin
                : pointer.y() >= viewport()->height() - margin ? margin : 0;
            if (step && currentItem()) {
                auto* bar = verticalScrollBar();
                bar->setValue(bar->value() + step);
                locate(pointer);
            }
        });
        setVerticalScrollMode(ScrollPerPixel);
        setMinimumHeight(fontMetrics().height() * 5);
        marker->setAttribute(Qt::WA_TransparentForMouseEvents);
        marker->setBackgroundRole(QPalette::Highlight);
        marker->setForegroundRole(QPalette::Highlight);
        marker->setLineWidth(2);
        marker->hide();
        dividerKey = rows.first().toMap().value("dividerKey").toString();
        QSet<QString> checks{dividerKey};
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
