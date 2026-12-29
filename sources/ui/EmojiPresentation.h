#pragma once

#include <algorithm>

#include <QFontMetricsF>
#include <QImageReader>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QUrl>

#include "EmojiFont.h"
#include "EmojiRaster.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/emoji/EmojiInfo.h"

namespace Mattermost::EmojiPresentation {

enum class Mode {
    Inline,
    Jumbo,
    Reaction,
    StatusInline,
    StatusJumbo,
};

constexpr qreal InlineScale = 1.3;
constexpr qreal JumboScale = 4.0;
constexpr int ReactionExtent = 16;
constexpr qreal StatusInlineScale = 1.5;
constexpr int StatusJumboExtent = 3 * ReactionExtent;

inline qreal fontScale(Mode mode)
{
    switch (mode) {
    case Mode::Jumbo:
        return JumboScale;
    case Mode::Inline:
        return InlineScale;
    case Mode::Reaction:
        return 1.0;
    case Mode::StatusInline:
        return StatusInlineScale;
    case Mode::StatusJumbo:
        return 3.0;
    }
    return InlineScale;
}

inline void applyUnicode(QTextDocument& document, Mode mode)
{
    const QString text = document.toPlainText();
    if (text.isEmpty()) {
        return;
    }

    const qreal scale = fontScale(mode);
    const QString emojiFamily = EmojiFont::legacyEmojiFontFamily();
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.toStart();

    int start = 0;
    while (true) {
        const int end = finder.toNextBoundary();
        if (end < 0) {
            break;
        }

        const QString grapheme = text.mid(start, end - start);
        if (!EmojiInfo::builtInNameForUnicode(grapheme).isEmpty()) {
            QTextCursor cursor(&document);
            cursor.setPosition(end); // charFormat reads the preceding character.

            qreal pointSize = cursor.charFormat().fontPointSize();
            if (pointSize <= 0.0) {
                pointSize = document.defaultFont().pointSizeF();
            }

            const int pixelSize = cursor.charFormat().font().pixelSize() > 0
                ? cursor.charFormat().font().pixelSize() : document.defaultFont().pixelSize();
            if (pointSize > 0.0 || pixelSize > 0) {
                cursor.setPosition(start, QTextCursor::KeepAnchor);
                QTextCharFormat emojiFormat;
                if (pointSize > 0.0)
                    emojiFormat.setFontPointSize(pointSize * scale);
                else
                    emojiFormat.setProperty(QTextFormat::FontPixelSize, qMax(1, qRound(pixelSize * scale)));
                if (!emojiFamily.isEmpty()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                    emojiFormat.setFontFamilies(QStringList {emojiFamily});
#else
                    emojiFormat.setFontFamily(emojiFamily);
#endif
                }
                cursor.mergeCharFormat(emojiFormat);
            }
        }

        start = end;
    }
}

inline QFont fontForMode(QFont font, Mode mode)
{
    font = EmojiFont::applySystemEmojiFamily(font);

    if (mode == Mode::Reaction) {
        if (font.pixelSize() <= 0) {
            font.setPixelSize(ReactionExtent);
        }
        return font;
    }

    const qreal scale = fontScale(mode);
    if (font.pointSizeF() > 0.0) {
        font.setPointSizeF(font.pointSizeF() * scale);
    } else if (font.pixelSize() > 0) {
        font.setPixelSize(std::max(1, qRound(font.pixelSize() * scale)));
    }
    return font;
}

inline int extent(const QFont& font, Mode mode)
{
    if (mode == Mode::Reaction) {
        return font.pixelSize() > 0 ? font.pixelSize() : ReactionExtent;
    }
    if (mode == Mode::StatusInline) {
        return qRound(extent(font, Mode::Reaction) * StatusInlineScale);
    }
    if (mode == Mode::StatusJumbo) {
        return StatusJumboExtent;
    }
    return std::max(1, qRound(QFontMetricsF(font).ascent() * fontScale(mode)));
}

inline QString imagePath(const QString& source)
{
    const QUrl url(source);
    return url.isLocalFile() ? url.toLocalFile() : source;
}

inline QSize imageSize(const QString& source, int targetExtent, bool capAtNativeSize)
{
    const QSize target(targetExtent, targetExtent);
    QImageReader reader(imagePath(source));
    // The custom-emoji cache historically stores every payload with a .gif
    // suffix even when the server returned PNG/JPEG. Inspect the bytes rather
    // than trusting the file name.
    reader.setDecideFormatFromContent(true);
    const QSize nativeSize = reader.size();
    if (!nativeSize.isValid() || nativeSize.isEmpty()) {
        return target;
    }

    QSize bounds = target;
    if (capAtNativeSize) {
        bounds.setWidth(std::min(bounds.width(), nativeSize.width()));
        bounds.setHeight(std::min(bounds.height(), nativeSize.height()));
    }

    const QSize scaled = nativeSize.scaled(bounds, Qt::KeepAspectRatio);
    return scaled.isValid() && !scaled.isEmpty() ? scaled : target;
}

inline QSize imageSize(const QString& source, const QFont& font, Mode mode)
{
    return imageSize(source, extent(font, mode), mode == Mode::Jumbo);
}

inline void apply(QTextImageFormat& imageFormat, const QFont& font, Mode mode,
                  const EmojiRegistry* registry = nullptr)
{
    if (!registry || !registry->isCustomEmojiPath(imageFormat.name())) {
        return;
    }

    const QSize size = imageSize(imageFormat.name(), font, mode);
    imageFormat.setWidth(size.width());
    imageFormat.setHeight(size.height());
    imageFormat.setVerticalAlignment(QTextCharFormat::AlignMiddle);
}

inline void apply(QTextDocument& document, Mode mode,
                  const EmojiRegistry* registry = nullptr)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) {
                continue;
            }

            QTextImageFormat imageFormat = fragment.charFormat().toImageFormat();
            if (!registry || !registry->isCustomEmojiPath(imageFormat.name())) {
                continue;
            }

            const QString source = imageFormat.name();
            apply(imageFormat, document.defaultFont(), mode, registry);
            // QTextDocument may use fast scaling when drawing image
            // resources. Preserve the original resource name while injecting
            // smoothly downsampled pixels for the requested display size.
            const QString resized = EmojiRaster::smoothedPath(
                source, QSize(qRound(imageFormat.width()),
                              qRound(imageFormat.height())));
            if (!resized.isEmpty()) {
                document.addResource(QTextDocument::ImageResource,
                                     QUrl(source), QImage(resized));
            }
            QTextCursor cursor(&document);
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
            cursor.setCharFormat(imageFormat);
        }
    }
}

inline QString normalizeHtml(const QString& html, const QFont& font, Mode mode,
                             const EmojiRegistry* registry = nullptr, int imageExtent = 0)
{
    static const QRegularExpression imageExpression(
        QStringLiteral(R"(<img\b[^>]*>)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression sourceExpression(
        QStringLiteral(R"(\bsrc\s*=\s*["']([^"']+)["'])"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression widthExpression(
        QStringLiteral(R"(\bwidth\s*=\s*["']?\d+(?:\.\d+)?["']?)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression heightExpression(
        QStringLiteral(R"(\bheight\s*=\s*["']?\d+(?:\.\d+)?["']?)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression styleExpression(
        QStringLiteral(R"(\bstyle\s*=\s*["']([^"']*)["'])"),
        QRegularExpression::CaseInsensitiveOption);

    QString result;
    result.reserve(html.size());
    int previousEnd = 0;

    QRegularExpressionMatchIterator matches = imageExpression.globalMatch(html);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const int start = static_cast<int>(match.capturedStart());
        const int end = static_cast<int>(match.capturedEnd());
        result += html.mid(previousEnd, start - previousEnd);

        QString tag = match.captured();
        const QRegularExpressionMatch sourceMatch = sourceExpression.match(tag);
        if (sourceMatch.hasMatch() && registry
            && registry->isCustomEmojiPath(sourceMatch.captured(1))) {
            const QSize size = imageSize(sourceMatch.captured(1), imageExtent > 0 ? imageExtent : extent(font, mode),
                                         mode == Mode::Jumbo);
            // QLabel's rich-text document is private; substitute a temporary,
            // smoothly rasterized thumbnail into the rendered HTML instead.
            const QString smoothed = EmojiRaster::smoothedUrl(
                sourceMatch.captured(1), size);
            if (!smoothed.isEmpty()) {
                tag.replace(sourceMatch.capturedStart(1),
                            sourceMatch.capturedLength(1), smoothed);
            }
            const QString width = QStringLiteral("width=\"%1\"").arg(size.width());
            const QString height = QStringLiteral("height=\"%1\"").arg(size.height());

            if (widthExpression.match(tag).hasMatch()) {
                tag.replace(widthExpression, width);
            } else {
                int insertion = tag.lastIndexOf(QLatin1Char('>'));
                if (insertion > 0 && tag.at(insertion - 1) == QLatin1Char('/')) {
                    --insertion;
                }
                tag.insert(insertion, QStringLiteral(" ") + width);
            }

            if (heightExpression.match(tag).hasMatch()) {
                tag.replace(heightExpression, height);
            } else {
                int insertion = tag.lastIndexOf(QLatin1Char('>'));
                if (insertion > 0 && tag.at(insertion - 1) == QLatin1Char('/')) {
                    --insertion;
                }
                tag.insert(insertion, QStringLiteral(" ") + height);
            }

            const QRegularExpressionMatch styleMatch = styleExpression.match(tag);
            if (styleMatch.hasMatch()) {
                QString style = styleMatch.captured(1);
                if (!style.contains(QStringLiteral("vertical-align"), Qt::CaseInsensitive)) {
                    if (!style.isEmpty() && !style.endsWith(QLatin1Char(';'))) {
                        style += QLatin1Char(';');
                    }
                    style += QStringLiteral("vertical-align:middle;");
                    tag.replace(styleMatch.capturedStart(1),
                                styleMatch.capturedLength(1),
                                style);
                }
            } else {
                int insertion = tag.lastIndexOf(QLatin1Char('>'));
                if (insertion > 0 && tag.at(insertion - 1) == QLatin1Char('/')) {
                    --insertion;
                }
                tag.insert(insertion,
                           QStringLiteral(" style=\"vertical-align:middle;\""));
            }
        }

        result += tag;
        previousEnd = end;
    }

    result += html.mid(previousEnd);
    return result;
}

} // namespace Mattermost::EmojiPresentation
