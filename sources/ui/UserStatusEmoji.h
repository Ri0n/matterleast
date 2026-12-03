#pragma once

#include <QFont>
#include <QPainter>
#include <QPixmap>
#include <QUrl>

#include "backend/emoji/EmojiRegistry.h"
#include "backend/types/UserCustomStatus.h"
#include "ui/EmojiFont.h"

namespace Mattermost::UserStatusEmoji {

using UserCustomStatus::isExpired;
using UserCustomStatus::name;
using UserCustomStatus::text;

inline QPixmap pixmap(EmojiRegistry& registry, const QString& emojiName,
                      int size, const QFont& baseFont)
{
    if (emojiName.isEmpty() || size <= 0) {
        return {};
    }
    const auto emoji = registry.resolveByName(emojiName);
    if (!emoji) {
        // CustomEmojiService resolves unknown server emoji asynchronously.
        return {};
    }

    const QString presentation = emoji->unicodeString.trimmed();
    const QString imagePrefix = QStringLiteral("src=\"");
    const int sourceStart = presentation.indexOf(imagePrefix);
    if (sourceStart >= 0) {
        const int begin = sourceStart + imagePrefix.size();
        const int end = presentation.indexOf(QLatin1Char('"'), begin);
        if (end <= begin) {
            return {};
        }
        QString source = presentation.mid(begin, end - begin);
        source.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        if (source.startsWith(QStringLiteral("file://"))) {
            source = QUrl(source).toLocalFile();
        }
        const QPixmap original(source);
        if (original.isNull()) {
            return {};
        }
        QPixmap result(size, size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QPixmap scaled = original.scaled(
            size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        painter.drawPixmap((size - scaled.width()) / 2,
                           (size - scaled.height()) / 2, scaled);
        return result;
    }

    if (presentation.isEmpty()) {
        return {};
    }
    QPixmap result(size, size);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    painter.setRenderHint(QPainter::TextAntialiasing);
    QFont font = EmojiFont::applySystemEmojiFamily(baseFont);
    font.setBold(false);
    font.setPixelSize(qMax(1, size - 1));
    painter.setFont(font);
    painter.drawText(QRect(0, 0, size, size),
                     Qt::AlignCenter, presentation);
    return result;
}

inline QPixmap pixmap(EmojiRegistry& registry, const BackendUser& user,
                      int size, const QFont& baseFont)
{
    return pixmap(registry, name(user), size, baseFont);
}

} // namespace Mattermost::UserStatusEmoji
