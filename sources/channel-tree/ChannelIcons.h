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

inline QIcon groupConversation(bool useTheme = true)
{
    if (useTheme) {
        const QIcon themed = QIcon::fromTheme(QStringLiteral("system-users"));
        if (!themed.isNull())
            return themed;
    }

    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QGuiApplication::palette().color(QPalette::Text));

    painter.drawEllipse(QRectF(4.0, 4.0, 7.0, 7.0));
    painter.drawEllipse(QRectF(13.0, 5.0, 6.0, 6.0));

    QPainterPath body;
    body.addRoundedRect(QRectF(2.5, 12.0, 10.5, 7.0), 3.5, 3.5);
    body.addRoundedRect(QRectF(11.5, 13.0, 10.0, 6.0), 3.0, 3.0);
    painter.drawPath(body);
    return QIcon(pixmap);
}

// All channel collections must use the same semantic icons, regardless of
// which sidebar tab renders them. Only DM rows use profile avatars.
inline QIcon conversation(int channelType, bool useTheme = true)
{
    switch (channelType) {
    case BackendChannel::publicChannel:
    case BackendChannel::groupChannel:
        return groupConversation(useTheme);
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
