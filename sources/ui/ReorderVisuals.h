// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractItemView>
#include <QLabel>
#include <QPointer>
#include <QVariantAnimation>
#include <QVector>
#include <functional>
#include <utility>

namespace Mattermost {

// Visual state for a local reorder. The view decides which rows form a block,
// how to suppress the source, and which drops are legal. No model edits here.
class ReorderVisuals final
{
    using SetGap = std::function<void(const QModelIndex&, int, int)>;
    struct Gap {
        QPersistentModelIndex index;
        int before = 0;
        int after = 0;
        int startBefore = 0;
        int startAfter = 0;
    };
    QAbstractItemView& view;
    SetGap setGap;
    QPointer<QLabel> preview;
    QPoint hotSpot;
    QVariantAnimation animation;
    QVector<Gap> gaps;
    QPersistentModelIndex target;
    int extent = 0;
    bool after = false;

    void frame(qreal progress)
    {
        for (auto& gap : gaps) {
            if (!gap.index.isValid()) continue;
            const int size = gap.index == target ? extent : 0;
            gap.before = qRound(gap.startBefore * (1 - progress) + (after ? 0 : size) * progress);
            gap.after = qRound(gap.startAfter * (1 - progress) + (after ? size : 0) * progress);
            setGap(gap.index, gap.before, gap.after);
        }
        view.doItemsLayout();
        view.viewport()->update();
    }

public:
    ReorderVisuals(QAbstractItemView& owner, SetGap apply)
        : view(owner), setGap(std::move(apply))
    {
        animation.setDuration(160);
        animation.setEasingCurve(QEasingCurve::OutCubic);
        animation.setStartValue(0.0);
        animation.setEndValue(1.0);
        QObject::connect(&animation, &QVariantAnimation::valueChanged, &animation,
                         [this](const QVariant& value) { frame(value.toReal()); });
    }
    ~ReorderVisuals() { removePreview(); }

    void capture(const QRect& block, const QPoint& press)
    {
        removePreview();
        auto* viewport = view.viewport();
        const auto rect = block.intersected(viewport->rect());
        if (rect.isEmpty()) return;
        preview = new QLabel(view.window());
        preview->setObjectName(QStringLiteral("reorderPreview"));
        preview->setAttribute(Qt::WA_TransparentForMouseEvents);
        preview->setAttribute(Qt::WA_NoMousePropagation);
        preview->setPixmap(viewport->grab(rect));
        preview->setFixedSize(rect.size());
        hotSpot = press - rect.topLeft();
        hotSpot.setX(qBound(0, hotSpot.x(), rect.width() - 1));
        hotSpot.setY(qBound(0, hotSpot.y(), rect.height() - 1));
    }

    void movePreview(const QPoint& pointer)
    {
        if (!preview) return;
        preview->move(view.viewport()->mapTo(preview->parentWidget(), pointer) - hotSpot);
        preview->show();
        preview->raise();
    }

    void removePreview() { delete preview.data(); }

    void open(const QModelIndex& anchor, bool trailing, int height, bool animate = true)
    {
        if (target == anchor && trailing == after && height == extent) return;
        animation.stop();
        target = anchor;
        after = trailing;
        extent = height;
        // Retarget from the displayed frame even if the pointer outruns the
        // animation. Keep only gaps that still contribute visible pixels.
        bool found = false;
        for (int i = int(gaps.size()) - 1; i >= 0; --i) {
            auto& gap = gaps[i];
            if (!gap.index.isValid() || (!gap.before && !gap.after)) {
                gaps.removeAt(i);
                continue;
            }
            gap.startBefore = gap.before;
            gap.startAfter = gap.after;
            found |= gap.index == target;
        }
        if (!found && target.isValid()) gaps.append(Gap{target});
        if (animate) animation.start();
        else frame(1);
    }

    void clear()
    {
        animation.stop();
        for (const auto& gap : std::as_const(gaps))
            if (gap.index.isValid()) setGap(gap.index, 0, 0);
        gaps.clear();
        target = QPersistentModelIndex();
        extent = 0;
    }
};

} // namespace Mattermost
