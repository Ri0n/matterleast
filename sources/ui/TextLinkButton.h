// SPDX-License-Identifier: MIT
#pragma once

#include <QEvent>
#include <QPainter>
#include <QToolButton>

namespace Mattermost {

// Keep button semantics while using the current theme's link color.
class TextLinkButton final : public QToolButton
{
public:
    explicit TextLinkButton(QWidget* parent) : QToolButton(parent)
    {
        setAutoRaise(true);
        setToolButtonStyle(Qt::ToolButtonTextOnly);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
    }

    QSize sizeHint() const override
    {
        return fontMetrics().size(Qt::TextShowMnemonic, text());
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave
            || event->type() == QEvent::Hide) {
            hovered = event->type() == QEvent::Enter;
            update();
        }
        return QToolButton::event(event);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setLayoutDirection(layoutDirection());
        painter.setPen(palette().color(isEnabled() ? QPalette::Link : QPalette::ButtonText));
        QFont labelFont = font();
        labelFont.setUnderline(isEnabled() && (hovered || hasFocus()));
        painter.setFont(labelFont);
        painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextShowMnemonic, text());
    }

private:
    bool hovered = false;
};

} // namespace Mattermost
