#pragma once

#include "ui/FocusColor.h"
#include <QAbstractButton>
#include <QPainter>

namespace Mattermost {

enum class ButtonSelection { None, Tinted, Solid, FullRect };

inline constexpr qreal CompactButtonRadius = 4;

inline void paintButtonFeedback(QPainter& painter, const QAbstractButton& button,
                                ButtonSelection selection = ButtonSelection::None, bool tabClose = false)
{
    constexpr qreal radius = CompactButtonRadius;
    const QRectF bounds = QRectF(button.rect()).adjusted(1, 1, -1, -1);
    const bool enabled = button.isEnabled();
    const bool selected = button.isChecked() && selection != ButtonSelection::None;
    const bool fullRect = selection == ButtonSelection::FullRect;
    const bool solid = selected && (fullRect || selection == ButtonSelection::Solid);
    const bool focused = enabled && button.hasFocus()
        && button.window()->testAttribute(Qt::WA_KeyboardFocusChange);
    const bool interacting = enabled && (button.underMouse() || button.isDown());
    if (!selected && !interacting && !focused)
        return;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor accent = button.palette().color(QPalette::Highlight);
    const QColor focus = selectionColor();
    if (selected || interacting) {
        const bool custom = focus.isValid() && !tabClose;
        QColor fill = custom ? (selected || button.isDown() ? focus : hoverColor()) : accent;
        if ((solid || (selected && custom)) && interacting) {
            const int factor = button.isDown() ? 130 : 115;
            fill = fill.lightness() > 127 ? fill.darker(factor) : fill.lighter(factor);
        }
        const qreal opacity = (solid || custom) ? 1.0
            : selected ? (interacting ? (button.isDown() ? 0.44 : 0.34) : 0.24)
                       : (button.isDown() ? 0.26 : 0.14);
        if (tabClose) {
            const bool dark = button.palette().color(QPalette::Window).lightness() < 128;
            static const QColor darkThemeCloseColor(255, 92, 98);
            static const QColor lightThemeCloseColor(235, 45, 60);
            fill = dark ? darkThemeCloseColor : lightThemeCloseColor;
            fill.setAlphaF(dark ? (button.isDown() ? 0.50 : 0.32) : opacity);
        } else {
            fill.setAlphaF((custom ? fill.alphaF() : opacity) * (enabled ? 1.0 : 0.35));
        }
        if (fullRect) {
            painter.fillRect(button.rect(), fill);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            painter.drawRoundedRect(bounds, radius, radius);
        }
        if (selected && !solid && !custom) {
            QColor edge = accent;
            edge.setAlphaF(enabled ? 0.55 : 0.2);
            // Keep the outer edge of the centered stroke on the fill boundary.
            painter.setPen(QPen(edge, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(bounds.adjusted(0.5, 0.5, -0.5, -0.5),
                                    radius - 0.5, radius - 0.5);
        }
    }
    if (focused) {
        QPen pen(solid && !focus.isValid() ? button.palette().color(QPalette::HighlightedText) : accent);
        pen.setStyle(Qt::DotLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
    }
    painter.restore();
}

} // namespace Mattermost
