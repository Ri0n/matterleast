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
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

#include "backend/types/BackendChannel.h"

namespace Mattermost {
namespace ChannelIcons {

inline QIcon channel()
{
    // Do not use theme icons such as "irc-channel-active" here: depending on
    // the desktop theme they can encode an active/online state. Channels do not
    // have presence; only direct conversations with real users do.
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QGuiApplication::palette().color(QPalette::Text));
    QFont font = QGuiApplication::font();
    font.setBold(true);
    font.setPixelSize(18);
    painter.setFont(font);
    painter.drawText(pixmap.rect(), Qt::AlignCenter, QStringLiteral("#"));
    return QIcon(pixmap);
}

inline QIcon member()
{
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor color = QGuiApplication::palette().color(QPalette::Text);
    QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    painter.drawEllipse(QRectF(8.5, 4.5, 7.0, 7.0));
    QPainterPath shoulders;
    shoulders.moveTo(5.5, 20.0);
    shoulders.cubicTo(6.0, 15.8, 8.4, 13.8, 12.0, 13.8);
    shoulders.cubicTo(15.6, 13.8, 18.0, 15.8, 18.5, 20.0);
    painter.drawPath(shoulders);
    return QIcon(pixmap);
}

inline QIcon privateChannel()
{
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QColor color = QGuiApplication::palette().color(QPalette::Text);
    QPen pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    QPainterPath shackle;
    shackle.moveTo(8.0, 11.0);
    shackle.lineTo(8.0, 8.5);
    shackle.cubicTo(8.0, 5.6, 10.0, 4.0, 12.0, 4.0);
    shackle.cubicTo(14.0, 4.0, 16.0, 5.6, 16.0, 8.5);
    shackle.lineTo(16.0, 11.0);
    painter.drawPath(shackle);

    // Keep the lock visually as light as the public-channel '#': the outline
    // communicates privacy without turning every private row into a dark badge.
    painter.drawRoundedRect(QRectF(6.0, 10.0, 12.0, 10.0), 2.0, 2.0);
    return QIcon(pixmap);
}

inline QIcon groupConversation()
{
    // Use the same wire-style glyph on every platform. Desktop icon themes
    // may supply a colored badge for system-users instead of a symbolic icon.
    const QColor color = QGuiApplication::palette().color(QPalette::Text);
    QIcon icon;
    for (const int edge : {16, 24, 32, 48, 64}) {
        QPixmap pixmap(edge, edge);
        pixmap.fill(Qt::transparent);
        {
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.scale(edge / 24.0, edge / 24.0);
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
        }
        icon.addPixmap(pixmap);
    }
    return icon;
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
