// SPDX-License-Identifier: MIT
#pragma once

#include "ui/EmojiRaster.h"
#include <QCache>

namespace Mattermost {

struct AnimatedEmojiPreview {
    QByteArray format;
    QImage first;
};

// GUI thread only. Callers must check the message's registry before lookup.
// QITE owns playback independently of these static document fallbacks.
inline AnimatedEmojiPreview animatedEmojiPreview(const QString& path, const QSize& size)
{
    if (size.isEmpty() || path.contains(QStringLiteral("://")))
        return {};
    const QFileInfo info(path);
    if (!info.isAbsolute() || !info.isFile())
        return {};

    static QCache<QString, AnimatedEmojiPreview> cache(1024 * 1024);
    const auto key = path + QLatin1Char('\n') + QString::number(info.size())
        + QLatin1Char('/') + QString::number(info.lastModified().toMSecsSinceEpoch())
        + QLatin1Char('/') + QString::number(size.width()) + QLatin1Char('x') + QString::number(size.height());
    if (const auto* hit = cache.object(key))
        return *hit;

    const auto format = EmojiRaster::animationFormat(path);
    if (format.isEmpty())
        return {};
    QImageReader reader(path, format);
    const auto decoded = reader.read();
    if (decoded.isNull())
        return {};
    const auto first = decoded.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (first.isNull())
        return {};
    const qint64 cost = first.sizeInBytes() + 2 * key.size() + 256;
    if (cost <= cache.maxCost())
        cache.insert(key, new AnimatedEmojiPreview{format, first}, int(cost));
    return {format, first};
}

} // namespace Mattermost
