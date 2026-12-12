// SPDX-License-Identifier: MIT
#include "MobileImageLayout.h"
#include "chat-area/ImageGridLayout.h"
#include <algorithm>

namespace Mattermost {
QVariantMap MobileImageLayout::calculate(const QVariantList& media, int width) const
{
    QVector<QSize> sizes;
    sizes.reserve(media.size());
    for (const auto& entry : media) {
        const auto data = entry.toMap();
        QSize size(data.value("width").toInt(), data.value("height").toInt());
        if (size.isEmpty() && data.value("video").toBool()) size = QSize(16, 9);
        sizes.append(size);
    }
    ImageGridLayout::Options options;
    options.maxWidth = std::min(width, options.maxWidth);
    const auto layout = ImageGridLayout::calculate(sizes, options);
    QVariantList tiles;
    for (const auto& rect : layout.items)
        tiles.append(QVariantMap{{"x", rect.x()}, {"y", rect.y()},
                                 {"tileWidth", rect.width()}, {"tileHeight", rect.height()}});
    return {{"width", layout.size.width()}, {"height", layout.size.height()}, {"items", tiles}};
}
}
