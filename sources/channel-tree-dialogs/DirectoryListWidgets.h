// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractButton>
#include <QListWidget>
#include <QMouseEvent>
#include <QPersistentModelIndex>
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
#include "ui/IconUtils.h"
#include "ui/AvatarUtils.h"

namespace Mattermost {

// Bounded/cached directories use a model/view delegate instead of allocating
// a QWidget per result. Keep the same visual hierarchy as sparse directories.
inline constexpr int DirectoryMetaRole = Qt::UserRole + 20;
inline constexpr int DirectoryStatusRole = Qt::UserRole + 21;
inline constexpr int DirectoryStatusIconRole = Qt::UserRole + 22;
inline constexpr int DirectoryRemoveRole = Qt::UserRole + 23;
inline constexpr int DirectoryProfileRole = Qt::UserRole + 24;

inline QIcon directoryAvatarIcon(QPixmap image, const QString& name, const QString& presence, const QPalette& palette)
{
    constexpr int size = 36;
    if (image.isNull()) {
        image = QPixmap(size, size);
        image.fill(palette.color(QPalette::Mid));
        QPainter painter(&image);
        painter.setPen(palette.color(QPalette::Text));
        painter.drawText(image.rect(), Qt::AlignCenter, name.left(1).toUpper());
    }
    return QIcon(AvatarUtils::withStatus(image, size, presence, 9, palette.color(QPalette::Base)));
}

inline int directoryStatusGap(const QFontMetrics& metrics)
{
    return metrics.horizontalAdvance(QStringLiteral("00"));
}

inline QColor directoryStatusColor(QColor foreground)
{
    foreground.setAlpha(179);
    return foreground;
}

class DirectoryItemDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static QRect avatarRect(const QRect& row)
    {
        return QRect(row.left() + 12, row.center().y() - 18, 36, 36);
    }
    static QRect removeRect(const QRect& row, const QFontMetrics& metrics, const QString& label)
    {
        if (label.isEmpty()) return {};
        const int width = qMin(qMax(0, row.width() - 72), metrics.horizontalAdvance(label) + 24);
        return QRect(row.right() - 12 - width + 1, row.top() + 6 + metrics.height() + 3,
                     width, metrics.height());
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        return QSize(0, qMax(54, option.fontMetrics.height() * 2 + 16));
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem styled(option);
        initStyleOption(&styled, index);
        styled.fontMetrics = QFontMetrics(styled.font);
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
            icon.paint(painter, avatarRect(styled.rect));
        }
        area.adjust(avatarSize + 8, 0, 0, 0);
        const QString status = index.data(DirectoryStatusRole).toString();
        const auto statusIcon = qvariant_cast<QIcon>(index.data(DirectoryStatusIconRole));
        const int iconWidth = statusIcon.isNull() ? 0 : 20;
        const int titleWidth = qMin(qMax(0, area.width()), styled.fontMetrics.horizontalAdvance(title));
        QRect titleArea(area.topLeft(), QSize(titleWidth, area.height()));
        painter->setPen(foreground);
        painter->drawText(titleArea, Qt::AlignTop | Qt::AlignLeft,
            styled.fontMetrics.elidedText(title, Qt::ElideRight, titleWidth));
        QColor secondary = foreground;
        secondary.setAlpha(184);
        painter->setPen(secondary);
        const int statusOffset = titleWidth + directoryStatusGap(styled.fontMetrics);
        if ((!status.isEmpty() || !statusIcon.isNull()) && area.width() > statusOffset) {
            QRect statusArea = area.adjusted(statusOffset, 0, 0, 0);
            if (iconWidth && statusArea.width() >= iconWidth) {
                statusIcon.paint(painter, QRect(statusArea.topLeft(), QSize(16, 16)));
                statusArea.adjust(iconWidth, 0, 0, 0);
            }
            painter->setPen(directoryStatusColor(foreground));
            painter->drawText(statusArea, Qt::AlignTop | Qt::AlignLeft,
                styled.fontMetrics.elidedText(status, Qt::ElideRight, qMax(0, statusArea.width())));
        }
        painter->setPen(secondary);
        QRect metaArea = area.adjusted(0, styled.fontMetrics.height() + 3, 0, 0);
        const QString remove = index.data(DirectoryRemoveRole).toString();
        const QRect removeArea = removeRect(styled.rect, styled.fontMetrics, remove);
        if (!removeArea.isEmpty()) {
            metaArea.setRight(removeArea.left() - 6);
            const auto linkColor = selected ? foreground : styled.palette.color(QPalette::Link);
            const int extent = qMin(14, removeArea.height());
            auto& cached = removeIcons_[selected ? 1 : 0];
            if (cached.first != linkColor) {
                cached.first = linkColor;
                cached.second = IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/trash"), linkColor);
            }
            cached.second.paint(painter, QRect(removeArea.left(), removeArea.center().y() - extent / 2, extent, extent));
            painter->setPen(linkColor);
            const QRect textArea = removeArea.adjusted(extent + 4, 0, 0, 0);
            const auto label = styled.fontMetrics.elidedText(remove, Qt::ElideRight, qMax(0, textArea.width()));
            painter->drawText(textArea, Qt::AlignTop | Qt::AlignLeft, label);
            QPen dotted(linkColor);
            dotted.setStyle(Qt::DotLine);
            painter->setPen(dotted);
            painter->drawLine(textArea.bottomLeft(), QPoint(textArea.left() + styled.fontMetrics.horizontalAdvance(label), textArea.bottom()));
            painter->setPen(secondary);
        }
        painter->drawText(metaArea, Qt::AlignTop | Qt::AlignLeft, styled.fontMetrics.elidedText(
                index.data(DirectoryMetaRole).toString(), Qt::ElideRight, qMax(0, metaArea.width())));
        QColor separator = styled.palette.color(QPalette::Mid);
        separator.setAlpha(70);
        painter->fillRect(styled.rect.left(), styled.rect.bottom(), styled.rect.width(), 1, separator);
        painter->restore();
    }
private:
    mutable QPair<QColor, QIcon> removeIcons_[2];
};

// Share hit testing with the painted row geometry. Profile/action clicks
// are independent of selection and never activate a conversation or group.
class DirectoryItemList final : public QListWidget
{
public:
    explicit DirectoryItemList(QWidget* parent = nullptr) : QListWidget(parent)
    {
        setUniformItemSizes(true);
        setItemDelegate(new DirectoryItemDelegate(this));
        setMouseTracking(true);
    }
    std::function<void(QListWidgetItem&)> profileRequested;
    std::function<void(QListWidgetItem&)> removeRequested;
protected:
    bool viewportEvent(QEvent* event) override
    {
        const auto type = event->type();
        if (type == QEvent::Leave) {
            viewport()->unsetCursor();
            pressed_ = QPersistentModelIndex();
            pressedAction_ = 0;
        }
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease
            && type != QEvent::MouseButtonDblClick && type != QEvent::MouseMove)
            return QListWidget::viewportEvent(event);
        const auto* mouse = static_cast<QMouseEvent*>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const auto pos = mouse->position().toPoint();
#else
        const auto pos = mouse->pos();
#endif
        const auto index = indexAt(pos);
        auto* entry = index.isValid() ? item(index.row()) : nullptr;
        int action = 0;
        if (entry) {
            const auto rect = visualItemRect(entry);
            if (profileRequested && entry->data(DirectoryProfileRole).toBool()
                && DirectoryItemDelegate::avatarRect(rect).contains(pos)) action = 1;
            else if (removeRequested && DirectoryItemDelegate::removeRect(rect,
                QFontMetrics(entry->font().resolve(font())), entry->data(DirectoryRemoveRole).toString()).contains(pos))
                action = 2;
        }
        if (type == QEvent::MouseMove) {
            if (action) viewport()->setCursor(Qt::PointingHandCursor);
            else viewport()->unsetCursor();
            if (pressedAction_) return true;
            return QListWidget::viewportEvent(event);
        }
        if (mouse->button() != Qt::LeftButton) return QListWidget::viewportEvent(event);
        if (type == QEvent::MouseButtonDblClick && action) {
            pressed_ = QPersistentModelIndex();
            pressedAction_ = 0;
            return true;
        }
        if (type == QEvent::MouseButtonPress) {
            pressed_ = action ? QPersistentModelIndex(index) : QPersistentModelIndex();
            pressedAction_ = action;
            return action || QListWidget::viewportEvent(event);
        }
        if (type == QEvent::MouseButtonRelease) {
            const int pressed = pressedAction_;
            const bool activate = pressed && pressed == action && pressed_ == index;
            pressed_ = QPersistentModelIndex();
            pressedAction_ = 0;
            if (activate && entry) {
                if (action == 1) profileRequested(*entry);
                else removeRequested(*entry);
                return true;
            }
            return pressed || action || QListWidget::viewportEvent(event);
        }
        return QListWidget::viewportEvent(event);
    }
private:
    QPersistentModelIndex pressed_;
    int pressedAction_ = 0;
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
        setCursor(Qt::PointingHandCursor);
    }
    void setSymbolicIcon(const QString& path) { iconPath_ = path; symbolicIcon_ = QIcon(); updateGeometry(); update(); }
    QSize sizeHint() const override
    {
        return QSize(fontMetrics().horizontalAdvance(text()) + 6 + (iconPath_.isEmpty() ? 0 : 20),
                     qMax(fontMetrics().height(), iconPath_.isEmpty() ? 0 : 16) + 6);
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
        auto area = rect().adjusted(3, 0, -3, -3);
        if (!iconPath_.isEmpty()) {
            if (symbolColor_ != color || symbolicIcon_.isNull()) {
                symbolColor_ = color;
                symbolicIcon_ = IconUtils::tintedSymbolicIcon(iconPath_, color);
            }
            symbolicIcon_.paint(&p, QRect(area.left(), area.center().y() - 8, 16, 16));
            area.adjust(20, 0, 0, 0);
        }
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
    QString iconPath_;
    QIcon symbolicIcon_;
    QColor symbolColor_;
};
} // namespace Mattermost
