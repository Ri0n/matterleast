/**
 * @file ChannelIcons.h
 * @brief Lightweight fallback icons for channel rows without user avatars.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <QGuiApplication>
#include <QIcon>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

#include "backend/types/BackendChannel.h"

namespace Mattermost {
namespace ChannelIcons {

// Keep paths in a 24-unit coordinate system. Paint on the target device so
// expanded rows and fractional display scales never enlarge a small bitmap.
class GlyphEngine final : public QIconEngine
{
public:
    using Draw = void (*)(QPainter&, const QColor&);
    explicit GlyphEngine(Draw draw) : draw_(draw), color_(QGuiApplication::palette().color(QPalette::Text)) {}
    QIconEngine* clone() const override { return new GlyphEngine(*this); }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode, QIcon::State) override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.topLeft());
        painter->scale(rect.width() / 24.0, rect.height() / 24.0);
        draw_(*painter, color_);
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, result.rect(), mode, state);
        painter.end();
        return result;
    }

private:
    Draw draw_;
    QColor color_;
};

inline QIcon channel()
{
    return QIcon(new GlyphEngine([](QPainter& painter, const QColor& color) {
        painter.setPen(color);
        QFont font = QGuiApplication::font();
        font.setBold(true);
        font.setPixelSize(18);
        painter.setFont(font);
        painter.drawText(QRect(0, 0, 24, 24), Qt::AlignCenter, QStringLiteral("#"));
    }));
}

inline QIcon member()
{
    return QIcon(new GlyphEngine([](QPainter& painter, const QColor& color) {
        painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(8.5, 4.0, 7.0, 7.0));
        QPainterPath shoulders;
        shoulders.moveTo(5.0, 20.0);
        shoulders.cubicTo(5.5, 15.8, 8.4, 13.8, 12.0, 13.8);
        shoulders.cubicTo(15.6, 13.8, 18.5, 15.8, 19.0, 20.0);
        painter.drawPath(shoulders);
    }));
}

inline QIcon mentions()
{
    return QIcon(new GlyphEngine([](QPainter& painter, const QColor& color) {
        painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(12, 12), 3.5, 3.5);
        QPainterPath stroke;
        stroke.moveTo(15.5, 8.5);
        stroke.lineTo(15.5, 13);
        stroke.cubicTo(15.5, 16.5, 20, 16, 20, 12);
        stroke.arcTo(QRectF(4, 4, 16, 16), 0, 300);
        painter.drawPath(stroke);
    }));
}

inline QIcon privateChannel()
{
    return QIcon(new GlyphEngine([](QPainter& painter, const QColor& color) {
        QPen pen(color, 1.8, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);

        QPainterPath lock;
        lock.moveTo(8.0, 10.0);
        lock.lineTo(8.0, 8.0);
        lock.cubicTo(8.0, 2.5, 16.0, 2.5, 16.0, 8.0);
        lock.lineTo(16.0, 10.0);
        lock.addRoundedRect(QRectF(5.0, 10.0, 14.0, 10.5), 2.0, 2.0);
        painter.drawPath(lock);
    }));
}

inline QIcon groupConversation()
{
    return QIcon(new GlyphEngine([](QPainter& painter, const QColor& color) {
        // Optically balance the wider two-person outline with the lock.
        // Keep the icon slot and approximately the same stroke weight.
        painter.translate(12.0, 12.0);
        painter.scale(0.85, 0.85);
        painter.translate(-12.0, -12.0);
        painter.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);

        // Rear member: exposed head and shoulder contours only.
        painter.drawEllipse(QRectF(14.0, 4.0, 5.5, 5.5));
        QPainterPath rear;
        rear.moveTo(15.8, 12.1);
        rear.cubicTo(19.0, 11.5, 21.0, 14.1, 21.0, 17.3);
        rear.lineTo(21.0, 18.4);
        rear.lineTo(17.6, 18.4);
        painter.drawPath(rear);

        // Foreground member remains distinct at sidebar icon sizes.
        painter.drawEllipse(QRectF(5.0, 3.6, 7.0, 7.0));
        QPainterPath front;
        front.moveTo(2.8, 20.0);
        front.lineTo(2.8, 18.1);
        front.cubicTo(2.8, 14.7, 5.2, 13.0, 8.5, 13.0);
        front.cubicTo(11.8, 13.0, 14.2, 14.7, 14.2, 18.1);
        front.lineTo(14.2, 20.0);
        front.closeSubpath();
        painter.drawPath(front);
    }));
}

// All channel collections must use the same semantic icons, regardless of
// which sidebar tab renders them. Only DM rows use profile avatars.
inline QIcon conversation(int channelType)
{
    switch (channelType) {
    case BackendChannel::publicChannel:
    case BackendChannel::groupChannel:
        return groupConversation();
    case BackendChannel::privateChannel:
        return privateChannel();
    case BackendChannel::directChannel:
    case BackendChannel::unknown:
        return QIcon();
    }
    return QIcon();
}

// Thread rows use the hash; it denotes the thread, not channel privacy.
inline QIcon thread()
{
    return channel();
}

} // namespace ChannelIcons
} // namespace Mattermost
