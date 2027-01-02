// SPDX-License-Identifier: MIT
#pragma once

#include <QColor>

namespace Mattermost {
struct ButtonColors {
    QColor text, hover, hoverText, active, activeText;
    bool operator!=(const ButtonColors& other) const
    {
        return text != other.text || hover != other.hover || hoverText != other.hoverText
            || active != other.active || activeText != other.activeText;
    }
};

struct SelectionColors {
    QColor destinationBackground;
    ButtonColors sidebarButtons, destinationButtons, headerButtons, chatButtons, composerButtons;
    QColor menuMuted, sidebarMuted, chatMuted;
    QColor sidebarDivider, chatDivider;
    QColor vimFocus;
    ButtonColors defaultButtons() const
    {
        return {buttonNormalText, buttonHover.isValid() ? buttonHover : hoverFill(36),
                buttonHoverText, button, buttonText};
    }
    void inheritButtons()
    {
        sidebarButtons = destinationButtons = headerButtons = chatButtons = composerButtons = defaultButtons();
    }
    QColor menuBackground{};
    QColor menuNormalText{};
    QColor menuHoverText{};
    QColor sidebarHover{};
    QColor sidebarHoverText{};
    QColor sidebarSelected{};
    QColor sidebarSelectedText{};
    QColor chatTextSelection{};
    QColor chatTextSelectionText{};
    QColor composerBackground{};
    QColor composerText{};
    QColor composerPlaceholder{};
    QColor composerTextSelection{};
    QColor composerTextSelectionText{};
    QColor messageText{};
    QColor messageHoverText{};
    QColor messageSelectedText{};
    QColor buttonNormalText{};
    QColor buttonHover{};
    QColor buttonHoverText{};
    QColor hover, menu, menuText, button, buttonText, message, messageHover;
    bool automaticHover = false;

    QColor menuSeparator() const
    {
        const auto blend = [](int background, int text) { return (4 * background + text + 2) / 5; };
        return QColor(blend(menuBackground.red(), menuNormalText.red()),
                      blend(menuBackground.green(), menuNormalText.green()),
                      blend(menuBackground.blue(), menuNormalText.blue()));
    }

    QColor hoverFill(int alpha) const
    {
        QColor fill = hover;
        if (automaticHover) fill.setAlpha(alpha);
        return fill;
    }

    QColor menuFill(bool selected, bool hovered, const QColor& base) const
    {
        const auto fill = selected ? menu : hovered ? hoverFill(31) : base;
        if (fill.alpha() == 255) return fill;
        const auto blend = [alpha = fill.alpha()](int bg, int fg) {
            return (bg * (255 - alpha) + fg * alpha + 127) / 255;
        };
        return QColor(blend(base.red(), fill.red()), blend(base.green(), fill.green()),
                      blend(base.blue(), fill.blue()));
    }

    QColor menuInk(bool selected, bool hovered) const
    {
        return selected ? menuText : hovered ? menuHoverText : menuNormalText;
    }
};
}
