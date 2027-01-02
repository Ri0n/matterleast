// SPDX-License-Identifier: MIT
#pragma once

#include "graphics/AppearancePalette.h"
#include <QPalette>
#include <QPainter>
#include <QVariant>
#include <QWidget>

namespace Mattermost {
inline constexpr char MenuFeedbackProperty[] = "_matterleast_menu_feedback";

inline constexpr char SymbolicMenuIconName[] = "matterleast-symbolic-menu";

inline void paintMenuFocus(QPainter& painter, const QRect& rect, const QColor& fill, QColor ink)
{
    ink = AppearancePalette::receiptColor(ink.isValid() ? ink : fill, fill);
    painter.save();
    painter.setPen(QPen(ink, 1, Qt::DotLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rect.adjusted(2, 2, -3, -3));
    painter.restore();
}

inline void paintSidebarSelection(QPainter& painter, const QRect& rect, const QColor& fill,
                                  const QColor& accent, int inset = 0)
{
    painter.fillRect(rect, fill);
    constexpr int width = 4;
    painter.fillRect(rect.right() + 1 - inset - width, rect.top(), width, rect.height(), accent);
}

enum class ButtonZone { Sidebar = 1, Header, Chat, Composer, Settings, Destination };
inline constexpr char ButtonZoneProperty[] = "_matterleast_button_zone";
inline void setButtonZone(QWidget* root, ButtonZone zone)
{
    root->setProperty(ButtonZoneProperty, static_cast<int>(zone));
}

inline QPalette composerPalette(const SelectionColors& colors)
{
    QPalette palette;
    if (colors.composerBackground.isValid()) {
        // Window inherits the footer surface, including the inline reply tint.
        palette.setColor(QPalette::Base, colors.composerBackground);
        palette.setColor(QPalette::Text, colors.composerText);
        palette.setColor(QPalette::PlaceholderText, colors.composerPlaceholder);
        palette.setColor(QPalette::Highlight, colors.composerTextSelection);
        palette.setColor(QPalette::HighlightedText, colors.composerTextSelectionText);
    }
    return palette;
}

// GUI-thread snapshot published before palette change events.
inline SelectionColors& selectionColors()
{
    static SelectionColors colors;
    return colors;
}
}
