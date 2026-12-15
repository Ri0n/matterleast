// SPDX-License-Identifier: MIT
#pragma once

#include <QColor>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QSvgRenderer>

namespace Mattermost {

// Shared by the live desktop timeline and the isolated scheme preview.
inline QPixmap chatWallpaperTile(const QColor& tint, int opacity)
{
    const QString key = QStringLiteral("matterleast-chat-wallpaper-") + tint.name() + QString::number(opacity);
    QPixmap tile;
    if (QPixmapCache::find(key, &tile))
        return tile;
    QSvgRenderer svg(QStringLiteral(":/chat/chat-pattern.svg"));
    if (!svg.isValid())
        return {};
    tile = QPixmap(640, 640);
    tile.fill(Qt::transparent);
    QPainter painter(&tile);
    svg.render(&painter);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    auto ink = tint;
    ink.setAlpha(opacity);
    painter.fillRect(tile.rect(), ink);
    painter.end();
    QPixmapCache::insert(key, tile);
    return tile;
}

} // namespace Mattermost
