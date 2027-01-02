/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#include "ThinSplitter.h"

#include <QColor>
#include <QPainter>
#include <QPalette>
#include <QRegion>
#include <QResizeEvent>
#include <QSplitterHandle>

namespace Mattermost {
namespace {

QColor separatorColor(const QPalette& palette)
{
    const QColor mid = palette.color(QPalette::Mid);
    const QColor background = palette.color(QPalette::Window);
    if (background.lightness() >= 128 || qAbs(mid.lightness() - background.lightness()) > 12)
        return mid;

    // Some dark system palettes make Mid nearly identical to Window. Blend
    // toward the theme's text color to keep a one-pixel edge discernible.
    const QColor foreground = palette.color(QPalette::WindowText);
    const auto mix = [](int bg, int fg) { return (bg * 7 + fg * 3 + 5) / 10; };
    const QColor candidate(mix(background.red(), foreground.red()),
                           mix(background.green(), foreground.green()),
                           mix(background.blue(), foreground.blue()));
    return candidate.lightness() > mid.lightness() ? candidate : mid;
}

class ThinSplitterHandle final : public QSplitterHandle
{
public:
    ThinSplitterHandle(Qt::Orientation orientation, QSplitter* parent)
        : QSplitterHandle(orientation, parent)
    {
        // QSplitter's normal tiny-handle mode grows the hit target on both
        // sides. Keep the same masked-paint / unmasked-mouse technique, but
        // make the overlap one-sided so the preceding pane remains untouched.
        setAttribute(Qt::WA_MouseNoMask, true);
        updateInteractionMargins();
    }

    QSize sizeHint() const override
    {
        const int extent = splitter()->handleWidth() == 0 ? 0 : ThinSplitter::VisibleHandleExtent;
        return QSize(extent, extent);
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QSplitterHandle::changeEvent(event);
        if (event->type() == QEvent::LayoutDirectionChange) {
            updateInteractionMargins();
            setMask(QRegion(contentsRect()));
        }
    }

    void resizeEvent(QResizeEvent* event) override
    {
        updateInteractionMargins();

        // Only the contents rect is visible. WA_MouseNoMask makes
        // the complete (larger) handle geometry remain interactive.
        setMask(QRegion(contentsRect()));

        // Deliberately bypass QSplitterHandle::resizeEvent(): Qt's built-in
        // tiny-handle implementation would replace our asymmetric margins
        // with symmetric overlap.
        QWidget::resizeEvent(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        if (contentsRect().isEmpty()) return;
        QPainter painter(this);
        // A handle with an explicit divider color uses it even on dark themes.
        const auto colors = palette();
        painter.fillRect(contentsRect(), colors.isBrushSet(QPalette::Active, QPalette::Mid)
            ? colors.color(QPalette::Mid) : separatorColor(colors));
    }

private:
    void updateInteractionMargins()
    {
        if (orientation() == Qt::Horizontal) {
            // QSplitter mirrors widget order in RTL layouts. Keep the overlap
            // on the logical following pane in both directions.
            if (splitter() && splitter()->isRightToLeft()) {
                setContentsMargins(ThinSplitter::TrailingHitPadding, 0, 0, 0);
            } else {
                setContentsMargins(0, 0, ThinSplitter::TrailingHitPadding, 0);
            }
        } else {
            setContentsMargins(0, 0, 0, ThinSplitter::TrailingHitPadding);
        }
    }
};

} // namespace

ThinSplitter::ThinSplitter(Qt::Orientation orientation, QWidget* parent)
    : QSplitter(orientation, parent)
{
    setHandleWidth(VisibleHandleExtent);
}

QSplitterHandle* ThinSplitter::createHandle()
{
    return new ThinSplitterHandle(orientation(), this);
}

} // namespace Mattermost
