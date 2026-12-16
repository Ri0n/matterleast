// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once
#include <QBuffer>
#include <QImageReader>

namespace Mattermost::ExternalImageDecode {

// Remote previews are bounded raster images only. Never hand arbitrary
// remote bytes or SVG to a rich-text renderer.
inline QImage raster(const QByteArray& bytes, int maxEdge)
{
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    const auto format = reader.format().toLower();
    const QSize size = reader.size();
    if (format.isEmpty() || format.startsWith("svg") || !size.isValid()
        || qint64(size.width()) * size.height() > 32000000)
        return {};
    reader.setAutoTransform(true);
    if (size.width() > maxEdge || size.height() > maxEdge)
        reader.setScaledSize(size.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio));
    auto image = reader.read();
    if (image.width() > maxEdge || image.height() > maxEdge)
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}
}
