// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractButton>
#include <QFontMetrics>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <functional>
#include <utility>
#include "widgets/LongListWidget.h"

namespace Mattermost {

// Only the viewport's materialized rows own QWidget controls.
class DirectoryListWidget final : public LongListWidget
{
public:
    using Factory = std::function<QWidget*(int)>;
    DirectoryListWidget(Factory factory, QWidget* parent)
        : LongListWidget(parent), factory_(std::move(factory)) {}
protected:
    QWidget* createItemWidget(int index) override { return factory_(index); }
private:
    Factory factory_;
};

class DirectoryRowWidget : public QWidget
{
public:
    explicit DirectoryRowWidget(QWidget* parent = nullptr) : QWidget(parent) {}
protected:
    void paintEvent(QPaintEvent* event) override
    {
        QWidget::paintEvent(event);
        QPainter painter(this);
        QColor separator = palette().color(QPalette::Mid);
        separator.setAlpha(70);
        painter.fillRect(0, height() - 1, width(), 1, separator);
    }
};

// Unlike a rich text label, this is focusable and keyboard-activatable.
// A read-only value remains visible but has no interactive decoration.
class InlineActionButton final : public QAbstractButton
{
public:
    explicit InlineActionButton(QWidget* parent = nullptr) : QAbstractButton(parent)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setFocusPolicy(Qt::StrongFocus);
    }
    QSize sizeHint() const override
    {
        return QSize(fontMetrics().horizontalAdvance(text()) + 6, fontMetrics().height() + 6);
    }
    QSize minimumSizeHint() const override { return sizeHint(); }
    void setInteractive(bool interactive)
    {
        interactive_ = interactive;
        setFocusPolicy(interactive ? Qt::StrongFocus : Qt::NoFocus);
        setCursor(interactive ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto color = palette().color(isEnabled() || !interactive_
            ? QPalette::Active : QPalette::Disabled,
            interactive_ && isEnabled() ? QPalette::Link : QPalette::WindowText);
        p.setPen(color);
        const auto area = rect().adjusted(3, 0, -3, -3);
        p.drawText(area, Qt::AlignVCenter | Qt::AlignLeft, text());
        if (interactive_) {
            QPen pen(color);
            pen.setStyle(underMouse() && isEnabled() ? Qt::SolidLine : Qt::DotLine);
            p.setPen(pen);
            const int y = (area.height() + fontMetrics().height()) / 2;
            p.drawLine(area.left(), y, area.left() + fontMetrics().horizontalAdvance(text()), y);
        }
        if (hasFocus()) {
            QStyleOptionFocusRect option;
            option.initFrom(this);
            option.rect = rect();
            style()->drawPrimitive(QStyle::PE_FrameFocusRect, &option, &p, this);
        }
    }
private:
    bool interactive_ = true;
};
} // namespace Mattermost
