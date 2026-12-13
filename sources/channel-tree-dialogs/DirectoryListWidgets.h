// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractButton>
#include <QApplication>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QFontMetrics>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <functional>
#include <utility>
#include "widgets/LongListWidget.h"

namespace Mattermost {

// Bounded/cached directories use a model/view delegate instead of allocating
// a QWidget per result. Keep the same visual hierarchy as sparse directories.
inline constexpr int DirectoryMetaRole = Qt::UserRole + 20;
inline constexpr int DirectoryStatusRole = Qt::UserRole + 21;
inline constexpr int DirectoryStatusIconRole = Qt::UserRole + 22;

class DirectoryItemDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        return QSize(0, qMax(54, option.fontMetrics.height() * 2 + 16));
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem styled(option);
        initStyleOption(&styled, index);
        const QString title = styled.text;
        const QIcon icon = styled.icon;
        styled.text.clear();
        styled.icon = QIcon();
        const auto* style = styled.widget ? styled.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &styled, painter, styled.widget);
        painter->save();
        painter->setFont(styled.font);
        const bool selected = styled.state & QStyle::State_Selected;
        const auto group = styled.state & QStyle::State_Enabled ? QPalette::Active : QPalette::Disabled;
        const auto foreground = styled.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text);
        QRect area = styled.rect.adjusted(12, 6, -12, -6);
        const int avatarSize = 36;
        if (!icon.isNull()) {
            icon.paint(painter, QRect(area.left(), area.center().y() - avatarSize / 2,
                                       avatarSize, avatarSize));
        }
        area.adjust(avatarSize + 8, 0, 0, 0);
        const QString status = index.data(DirectoryStatusRole).toString();
        const auto statusIcon = qvariant_cast<QIcon>(index.data(DirectoryStatusIconRole));
        const int iconWidth = statusIcon.isNull() ? 0 : 20;
        const int statusWidth = status.isEmpty() && statusIcon.isNull() ? 0
            : qMin(qMax(0, area.width() / 3), styled.fontMetrics.horizontalAdvance(status) + iconWidth + 6);
        QRect titleArea = area.adjusted(0, 0, -statusWidth, 0);
        painter->setPen(foreground);
        painter->drawText(titleArea, Qt::AlignTop | Qt::AlignLeft,
            styled.fontMetrics.elidedText(title, Qt::ElideRight, qMax(0, titleArea.width())));
        QColor secondary = foreground;
        secondary.setAlphaF(0.72);
        painter->setPen(secondary);
        if (statusWidth > 0) {
            QRect statusArea = area.adjusted(area.width() - statusWidth + 4, 0, 0, 0);
            if (iconWidth && statusArea.width() >= iconWidth) {
                statusIcon.paint(painter, QRect(statusArea.topLeft(), QSize(16, 16)));
                statusArea.adjust(iconWidth, 0, 0, 0);
            }
            painter->drawText(statusArea, Qt::AlignTop | Qt::AlignLeft,
                styled.fontMetrics.elidedText(status, Qt::ElideRight, qMax(0, statusArea.width())));
        }
        painter->drawText(area.adjusted(0, styled.fontMetrics.height() + 3, 0, 0),
            Qt::AlignTop | Qt::AlignLeft, styled.fontMetrics.elidedText(
                index.data(DirectoryMetaRole).toString(), Qt::ElideRight, qMax(0, area.width())));
        QColor separator = styled.palette.color(QPalette::Mid);
        separator.setAlpha(70);
        painter->fillRect(styled.rect.left(), styled.rect.bottom(), styled.rect.width(), 1, separator);
        painter->restore();
    }
};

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
