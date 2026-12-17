// SPDX-License-Identifier: MIT
#pragma once

#include <QColor>
#include <QDateTime>
#include <QFileInfo>
#include <QImageReader>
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

// The file is explicitly chosen by the user. Reject non-raster or oversized
// sources, and share the bounded pixmap between timeline and collection views.
inline QPixmap customChatWallpaper(const QString& path)
{
    const QFileInfo file(path);
    if (!file.isAbsolute() || !file.isFile() || file.size() > 64 * 1024 * 1024)
        return {};
    const auto key = QStringLiteral("matterleast-custom-wallpaper:") + file.absoluteFilePath()
        + QLatin1Char(':') + QString::number(file.size()) + QLatin1Char(':')
        + QString::number(file.lastModified().toMSecsSinceEpoch());
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap))
        return pixmap;
    QImageReader reader(file.absoluteFilePath());
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const auto format = reader.format().toLower();
    const auto size = reader.size();
    if (format.isEmpty() || format.startsWith("svg") || !size.isValid()
        || qint64(size.width()) * size.height() > 32000000)
        return {};
    constexpr int maxEdge = 1536; // also fits the default Qt pixmap-cache budget
    if (size.width() > maxEdge || size.height() > maxEdge)
        reader.setScaledSize(size.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio));
    auto image = reader.read();
    if (image.width() > maxEdge || image.height() > maxEdge)
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!image.isNull()) {
        pixmap = QPixmap::fromImage(image);
        QPixmapCache::insert(key, pixmap);
    }
    return pixmap;
}

// Center-crop the source rather than stretching or tiling a custom photo.
// Paint from the cached raster into the viewport, with no extra full-size
// per-chat backing pixmap.
inline void paintCustomChatWallpaper(QPainter& painter, const QRect& target, const QPixmap& pixmap)
{
    if (target.isEmpty() || pixmap.isNull())
        return;
    const qreal scale = qMax(qreal(target.width()) / pixmap.width(),
                            qreal(target.height()) / pixmap.height());
    const QSizeF sourceSize = QSizeF(target.size()) / scale;
    const QRectF source(QPointF((pixmap.width() - sourceSize.width()) / 2,
                                (pixmap.height() - sourceSize.height()) / 2), sourceSize);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawPixmap(QRectF(target), pixmap, source);
}

} // namespace Mattermost
