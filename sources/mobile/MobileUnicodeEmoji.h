// SPDX-License-Identifier: MIT
#pragma once

#include <QCryptographicHash>
#include <QDir>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QUrl>

#include "backend/emoji/EmojiInfo.h"
#include "ui/EmojiPresentation.h"
#include "ui/EmojiFont.h"

namespace Mattermost::MobileUnicodeEmoji {

// Keep color glyphs out of Quick's glyph atlas and text line metrics. Draw
// into an explicitly sized transparent image, just as for reaction glyphs.
inline QImage raster(const QString& glyph, int edge)
{
    QImage image(edge, edge, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing);
    auto font = EmojiFont::applySystemEmojiFamily(QGuiApplication::font());
    font.setPixelSize(qMax(1, qRound(edge * 0.72)));
    QRectF ink = QFontMetricsF(font).tightBoundingRect(glyph);
    const qreal largest = qMax(ink.width(), ink.height());
    if (largest > edge * 0.90) {
        font.setPixelSize(qMax(1, qRound(font.pixelSize() * edge * 0.90 / largest)));
        ink = QFontMetricsF(font).tightBoundingRect(glyph);
    }
    painter.setFont(font);
    painter.setPen(Qt::white);
    if (ink.isValid())
        painter.drawText(QPointF(edge / 2.0, edge / 2.0) - ink.center(), glyph);
    else
        painter.drawText(image.rect(), Qt::AlignCenter | Qt::TextSingleLine, glyph);
    painter.end();
    return image;
}

inline int extent(const QFont& font, bool jumbo = false)
{
    // Nominal text size, not a fallback emoji font's potentially huge ascent.
    const int pixelSize = font.pixelSize() > 0 ? font.pixelSize() : QFontInfo(font).pixelSize();
    const auto mode = jumbo ? EmojiPresentation::Mode::Jumbo : EmojiPresentation::Mode::Inline;
    return qBound(1, qRound(qMax(1, pixelSize) * EmojiPresentation::fontScale(mode)), 256);
}

// Only known, immutable Unicode graphemes are admitted to this process-local
// cache. One 128px PNG per glyph, independent of message, account, font size
// and viewport. Rich-text loaders receive a local URL, never remote input.
inline QString url(const QString& glyph)
{
    if (glyph.isEmpty() || EmojiInfo::builtInNameForUnicode(glyph).isEmpty())
        return {};
    static QHash<QString, QString> urls;
    const auto found = urls.constFind(glyph);
    if (found != urls.cend())
        return found.value();
    static QTemporaryDir directory(QDir::tempPath() + QStringLiteral("/matterleast-unicode-XXXXXX"));
    if (!directory.isValid())
        return {};
    const auto hash = QCryptographicHash::hash(glyph.toUtf8(), QCryptographicHash::Sha256).toHex();
    const QString path = directory.filePath(QString::fromLatin1(hash) + QStringLiteral(".png"));
    const auto image = raster(glyph, 128);
    if (image.isNull() || !image.save(path, "PNG"))
        return {};
    const QString result = QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
    urls.insert(glyph, result);
    return result;
}

} // namespace Mattermost::MobileUnicodeEmoji
