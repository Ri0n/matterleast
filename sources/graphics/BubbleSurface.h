/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of MatterLeast.
 *
 * MatterLeast is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * MatterLeast is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with MatterLeast. if not, see https://www.gnu.org/licenses/.
 */
#pragma once

#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace Mattermost::BubbleSurface {
inline void draw(QPainter& painter, const QPainterPath& path, const QColor& surface, const QColor& text)
{
    // A thin tone-matched outline keeps near-white surfaces distinct.
    // Two translucent offset fills give a shallow shadow without a
    // QGraphicsEffect, intermediate pixmap or per-row blur.
    const bool light = surface.lightnessF() > 0.5;
    QColor shadow(Qt::black);
    shadow.setAlpha(light ? 12 : 18);
    painter.fillPath(path.translated(0, 2), shadow);
    shadow.setAlpha(light ? 20 : 24);
    painter.fillPath(path.translated(0, 1), shadow);
    const qreal amount = light ? 0.17 : 0.12;
    const QColor border = QColor::fromRgbF(
        surface.redF() * (1 - amount) + text.redF() * amount,
        surface.greenF() * (1 - amount) + text.greenF() * amount,
        surface.blueF() * (1 - amount) + text.blueF() * amount);
    painter.setPen(QPen(border, 1.0));
    painter.setBrush(surface);
    painter.drawPath(path);
}

inline void drawMessage(QPainter& painter, const QRectF& bounds, bool avatarOnRight,
                        const QColor& fill, const QColor& text)
{
    const auto bubble = bounds.adjusted(0.5, 0.5, -0.5, -0.5);
    if (bubble.isEmpty()) return;
    QPainterPath path;
    const qreal radius = std::min({10.0, bubble.width() / 2, bubble.height() / 2});
    const qreal left = avatarOnRight ? radius : 0;
    const qreal right = avatarOnRight ? 0 : radius;
    // Trace one closed outline so the square avatar-side corner
    // does not introduce an internal seam when stroking the path.
    path.moveTo(bubble.left() + left, bubble.top());
    path.lineTo(bubble.right() - right, bubble.top());
    if (right > 0)
        path.quadTo(bubble.topRight(), QPointF(bubble.right(), bubble.top() + right));
    path.lineTo(bubble.right(), bubble.bottom() - radius);
    path.quadTo(bubble.bottomRight(), QPointF(bubble.right() - radius, bubble.bottom()));
    path.lineTo(bubble.left() + radius, bubble.bottom());
    path.quadTo(bubble.bottomLeft(), QPointF(bubble.left(), bubble.bottom() - radius));
    path.lineTo(bubble.left(), bubble.top() + left);
    if (left > 0)
        path.quadTo(bubble.topLeft(), QPointF(bubble.left() + left, bubble.top()));
    path.closeSubpath();
    draw(painter, path, fill, text);
}
} // namespace Mattermost::BubbleSurface
