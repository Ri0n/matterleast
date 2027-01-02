// SPDX-License-Identifier: MIT
#pragma once

#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <utility>

namespace Mattermost {

// Tint a detached copy so the cached mask stays independent of palette and state.
inline QPixmap tintSymbolicMask(QPixmap mask, const QColor& ink)
{
    if (mask.isNull() || !ink.isValid())
        return {};
    QPainter painter(&mask);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(QRectF(QPointF(), QSizeF(mask.size()) / mask.devicePixelRatioF()), ink);
    painter.end();
    return mask;
}

inline QPixmap tintedIconPixmap(const QIcon& icon, const QColor& ink,
                                const QSize& logicalSize, qreal scale)
{
    if (icon.isNull() || !ink.isValid() || logicalSize.isEmpty())
        return {};
    const QSize pixels = logicalSize * scale;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // The caller already chose the physical size, including Quick sourceSize.
    auto mask = icon.pixmap(pixels, 1.0);
#else
    auto mask = icon.pixmap(pixels);
#endif
    if (mask.isNull())
        return {};
    if (mask.size() != pixels)
        mask = mask.scaled(pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    mask.setDevicePixelRatio(scale);
    return tintSymbolicMask(std::move(mask), ink);
}

} // namespace Mattermost
