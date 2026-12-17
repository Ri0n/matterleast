// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileMarkdown.h"
#include "MobileUnicodeEmoji.h"

#include <QDesktopServices>
#include <QAbstractTextDocumentLayout>
#include <QQuickTextDocument>
#include <QTextLayout>
#include <QImage>
#include <QPalette>
#include "chat-area/post/UserMentionLinkifier.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ExternalImagePolicy.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextDocumentFragment>
#include <QHash>
#include <QFileInfo>
#include <QSet>
#include <QUrl>
#include <QVector>

#include "chat-area/post/MessageFormatter.h"
#include "backend/emoji/EmojiMessagePolicy.h"
#include "ui/EmojiPresentation.h"
#include "chat-area/outgoing-post/LocalAttachmentMarkdown.h"
#include <functional>

namespace Mattermost {

namespace {

// Walk full grapheme clusters (including variation selectors, ZWJ sequences,
// flags and skin tones) using the existing generated emoji catalog.
template<typename Callback>
void visitEmoji(const QString& text, Callback callback)
{
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.toStart();
    int start = 0;
    for (auto end = finder.toNextBoundary(); end >= 0; end = finder.toNextBoundary()) {
        if (end > start && (end - start > 1 || text.at(start).unicode() >= 128)) {
            const QString glyph = text.mid(start, end - start);
            const QString url = MobileUnicodeEmoji::url(glyph);
            if (!url.isEmpty()) callback(start, int(end), glyph, url);
        }
        start = int(end);
    }
}

void rasterizeUnicode(QTextDocument& document, const QFont& font, bool jumbo)
{
    struct Replacement { int start; int end; QString glyph; QString url; };
    QVector<Replacement> replacements;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        visitEmoji(block.text(), [&](int start, int end, const QString& glyph, const QString& url) {
            replacements.append({block.position() + start, block.position() + end, glyph, url});
        });
    }
    for (auto it = replacements.crbegin(); it != replacements.crend(); ++it) {
        QTextCursor cursor(&document);
        cursor.setPosition(it->start);
        cursor.setPosition(it->end, QTextCursor::KeepAnchor);
        const auto format = cursor.charFormat();
        const int size = MobileUnicodeEmoji::extent(format.font().resolve(font), jumbo);
        QTextImageFormat image;
        image.merge(format); // preserve anchors and surrounding formatting
        image.setObjectType(QTextFormat::ImageObject);
        image.setName(it->url);
        image.setProperty(QTextFormat::ImageAltText, it->glyph);
        image.setWidth(size);
        image.setHeight(size);
        image.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        cursor.insertImage(image);
    }
}

QVariantMap projectImages(const QString& message, int mediaCount,
    const std::function<int(const QString&)>& resolve, const QFont& font,
    const QColor& textColor, const QColor& linkColor,
    const QVariantMap* groupMentionIds = nullptr, const QString& teamName = {},
    bool enlargeEmojiOnly = false, EmojiRegistry* registry = nullptr,
    Account* mentionAccount = nullptr, bool projectExternalImages = false)
{
    QTextDocument document;
    document.setDefaultFont(font);
    MessageFormatter::buildMarkdownDocument(document, message, registry, textColor);
    const auto mode = enlargeEmojiOnly && isEmojiOnlyMessage(message, registry)
        ? EmojiPresentation::Mode::Jumbo : EmojiPresentation::Mode::Inline;
    if (groupMentionIds) {
        QPalette palette;
        palette.setColor(QPalette::Text, textColor);
        palette.setColor(QPalette::Link, linkColor);
        palette.setColor(QPalette::Highlight, linkColor);
        QHash<QString, QString> groups;
        for (auto it = groupMentionIds->cbegin(); it != groupMentionIds->cend(); ++it)
            groups.insert(it.key(), it.value().toString());
        UserMentionLinkifier::linkifyWithPalette(document, palette, groups, teamName);
    }

    const auto userMentions = UserMentionLinkifier::userMentions(document);
    if (mentionAccount) {
        for (const auto& username : userMentions) {
            if (const auto* user = mentionAccount->storage()->getUserByUsername(username)) {
                UserMentionLinkifier::setUserDisplayName(document, username, user->getDisplayName());
            } else if (auto* session = mentionAccount->backend();
                       session && mentionAccount->state() == AccountConnectionState::Connected) {
                UserProfileService::instance(*session).ensureUserByUsername(username);
            }
        }
    }

    // Inspect the parsed document, never regex-match Markdown code examples.
    // Only registry emoji stay as rich-text image objects. Authorized
    // attachments and external HTTP(S) images use separate typed delegates;
    // arbitrary file/resource URLs never reach the Quick image loader.
    struct Image { int position; int length; QString label; int mediaIndex; QTextImageFormat emoji; QUrl external; };
    QVector<Image> images;
    QVariantMap animations;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat())
                continue;
            const auto format = fragment.charFormat().toImageFormat();
            if (format.hasProperty(MessageFormatter::RegistryEmojiSourceProperty)) {
                // The shared formatter alone authorizes these images. Handle
                // both resource URLs and the session's cached local files.
                const auto source = EmojiRaster::sourcePath(
                    format.stringProperty(MessageFormatter::RegistryEmojiSourceProperty));
                QTextImageFormat emoji;
                if ((source.startsWith(QLatin1String(":/")) || QFileInfo(source).isAbsolute())
                    && QFileInfo::exists(source)) {
                    const QSize size = EmojiPresentation::imageSize(source, font, mode);
                    // Quick's rich-text loader consumes a real PNG URL even
                    // if the original is a small PNG/JPEG stored as *.gif.
                    const QString path = EmojiRaster::smoothedPath(source, size, true);
                    if (!path.isEmpty()) {
                        emoji = format;
                        const auto fallback = QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
                        emoji.setName(fallback);
                        // Reserve stable geometry, without painting a static
                        // first frame underneath an alpha animation.
                        if (enlargeEmojiOnly && !EmojiRaster::animationFormat(source).isEmpty()) {
                            const QString blank = path + QStringLiteral(".blank.png");
                            QImage transparent(1, 1, QImage::Format_ARGB32_Premultiplied);
                            transparent.fill(Qt::transparent);
                            if (QFileInfo::exists(blank) || transparent.save(blank, "PNG")) {
                                const auto placeholder = QUrl::fromLocalFile(blank).toString(QUrl::FullyEncoded);
                                const QUrl original = source.startsWith(QLatin1String(":/"))
                                    ? QUrl(QStringLiteral("qrc") + source) : QUrl::fromLocalFile(source);
                                animations.insert(placeholder, QVariantMap{
                                    {"image", fallback}, {"animationSource", original}, {"animated", true}});
                                emoji.setName(placeholder);
                            }
                        }
                        emoji.setWidth(size.width());
                        emoji.setHeight(size.height());
                        emoji.setVerticalAlignment(QTextCharFormat::AlignMiddle);
                    }
                }
                // A missing or corrupt trusted image remains its original
                // shortcode, never an anonymous attachment placeholder.
                images.append({fragment.position(), fragment.length(), format.toolTip(), -1, emoji, {}});
                continue;
            }
            const auto alt = format.stringProperty(QTextFormat::ImageAltText);
            const auto index = resolve(format.name());
            const QUrl external = index < 0 && projectExternalImages
                ? ExternalImagePolicy::url(format.name()) : QUrl();
            images.append({fragment.position(), fragment.length(),
                           alt.isEmpty() ? QObject::tr("[Image]") : alt, index, {}, external});
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        if (it->mediaIndex >= 0 || !it->external.isEmpty())
            continue;
        QTextCursor cursor(&document);
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        if (!it->emoji.name().isEmpty())
            cursor.setCharFormat(it->emoji);
        else
            cursor.insertText(it->label, QTextCharFormat());
    }

    // Registry images have already been classified. These new local images
    // are generated solely from parsed Unicode text, never arbitrary URLs.
    rasterizeUnicode(document, font, mode == EmojiPresentation::Mode::Jumbo);

    QVector<QPair<int, int>> links;
    struct InlineImage { int position; int mediaIndex; QUrl external; QString label; };
    QVector<InlineImage> inlineImages;
    bool hasExternal = false;
    QSet<int> inlineIndices;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid())
                continue;
            const auto format = fragment.charFormat();
            if (format.isAnchor())
                links.append({fragment.position(), fragment.length()});
            if (format.isImageFormat()
                && !format.hasProperty(MessageFormatter::RegistryEmojiSourceProperty)) {
                const auto image = format.toImageFormat();
                const int index = resolve(image.name());
                const QUrl external = index < 0 && projectExternalImages
                    ? ExternalImagePolicy::url(image.name()) : QUrl();
                if (index >= 0 || !external.isEmpty()) {
                    const auto alt = image.stringProperty(QTextFormat::ImageAltText);
                    for (int offset = 0; offset < fragment.length(); ++offset)
                        inlineImages.append({fragment.position() + offset, index, external,
                                             alt.isEmpty() ? QObject::tr("[Image]") : alt});
                    if (index >= 0) inlineIndices.insert(index);
                    else hasExternal = true;
                }
            }
        }
    }
    QTextCharFormat linkStyle;
    linkStyle.setForeground(linkColor);
    for (const auto& link : links) {
        QTextCursor cursor(&document);
        cursor.setPosition(link.first);
        cursor.setPosition(link.first + link.second, QTextCursor::KeepAnchor);
        cursor.mergeCharFormat(linkStyle);
    }
    QVariantList remaining;
    for (int index = 0; index < mediaCount; ++index)
        if (!inlineIndices.contains(index))
            remaining.append(index);
    if (inlineImages.isEmpty())
        return {{"html", document.toHtml()}, {"parts", QVariantList{}}, {"remaining", remaining},
                {"naturalWidth", document.idealWidth()}, {"animations", animations},
                {"userMentions", userMentions}};

    // Fragment selection across a QTextTable can include more structure
    // than the requested character range. Remove attachment image objects
    // before serializing any fragment, keeping UTF-16 positions. Registry
    // emoji are already sanitized and remain inline in text fragments.
    for (auto it = inlineImages.crbegin(); it != inlineImages.crend(); ++it) {
        QTextCursor cursor(&document);
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + 1, QTextCursor::KeepAnchor);
        cursor.insertText(QString(QChar(0x200b)), QTextCharFormat());
    }
    QVariantList parts;
    const auto addText = [&](int from, int to) {
        if (from >= to)
            return;
        QTextCursor cursor(&document);
        cursor.setPosition(from);
        cursor.setPosition(to, QTextCursor::KeepAnchor);
        const QTextDocumentFragment fragment(cursor);
        if (!fragment.toPlainText().trimmed().isEmpty())
            parts.append(QVariantMap{{"html", fragment.toHtml()}, {"mediaIndex", -1}});
    };
    int start = 0;
    for (const auto& image : inlineImages) {
        addText(start, image.position);
        if (image.external.isEmpty())
            parts.append(QVariantMap{{"mediaIndex", image.mediaIndex}});
        else
            parts.append(QVariantMap{{"mediaIndex", -1},
                                     {"externalUrl", image.external.toString(QUrl::FullyEncoded)},
                                     {"label", image.label}});
        start = image.position + 1;
    }
    addText(start, document.characterCount() - 1);
    return {{"html", QString()}, {"parts", parts}, {"remaining", remaining}, {"naturalWidth", hasExternal ? 320 : 0},
            {"animations", animations}, {"userMentions", userMentions}};
}

} // namespace

QString MobileMarkdown::displayLabel(const QString& text, const QFont& font) const
{
    QString styled;
    int previous = 0;
    const int size = MobileUnicodeEmoji::extent(font);
    visitEmoji(text, [&](int start, int end, const QString&, const QString& url) {
        styled += text.mid(previous, start - previous).toHtmlEscaped();
        styled += QStringLiteral("<img src=\"%1\" width=\"%2\" height=\"%2\" align=\"middle\">")
            .arg(url.toHtmlEscaped()).arg(size);
        previous = end;
    });
    return styled + text.mid(previous).toHtmlEscaped();
}

QString MobileMarkdown::render(const QString& message, const QFont& font,
                               const QColor& textColor, const QColor& linkColor,
                               const QVariantMap& groupMentionIds, QObject* emojiRegistry,
                               quint64 emojiRevision) const
{
    Q_UNUSED(emojiRevision);
    return projectImages(message, 0, [](const QString&) { return -1; },
        font, textColor, linkColor, &groupMentionIds, {}, false,
        qobject_cast<EmojiRegistry*>(emojiRegistry)).value(QStringLiteral("html")).toString();
}

QVariantMap MobileMarkdown::project(const QString& message, const QVariantList& media,
                                    const QFont& font, const QColor& textColor,
                                    const QColor& linkColor, const QVariantMap& groupMentionIds,
                                    const QString& teamName, QObject* emojiRegistry,
                                    quint64 emojiRevision, QObject* mentionAccount,
                                    quint64 mentionNameRevision) const
{
    Q_UNUSED(emojiRevision);
    Q_UNUSED(mentionNameRevision);
    QHash<QString, int> allowed;
    for (int index = 0; index < media.size(); ++index) {
        const auto file = media.at(index).toMap();
        const auto id = file.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && !file.value(QStringLiteral("video")).toBool())
            allowed.insert(id, index);
    }
    return projectImages(message, int(media.size()), [&allowed](const QString& source) {
        return allowed.value(MessageFormatter::attachmentFileIdForImageSource(source), -1);
    }, font, textColor, linkColor, &groupMentionIds, teamName, true,
        qobject_cast<EmojiRegistry*>(emojiRegistry), qobject_cast<Account*>(mentionAccount), true);
}

QVariantMap MobileMarkdown::projectDraft(const QString& message, const QVariantList& imageFlags,
                                         const QFont& font, const QColor& textColor,
                                         const QColor& linkColor, QObject* emojiRegistry) const
{
    return projectImages(message, int(imageFlags.size()), [&imageFlags](const QString& source) {
        const int index = LocalAttachmentMarkdown::attachmentIndexForUri(source);
        return index >= 0 && index < imageFlags.size() && imageFlags.at(index).toBool() ? index : -1;
    }, font, textColor, linkColor, nullptr, {}, false,
        qobject_cast<EmojiRegistry*>(emojiRegistry));
}

QVariantList MobileMarkdown::animationPlacements(QObject* quickDocument,
                                                const QVariantMap& animations) const
{
    const auto* quick = qobject_cast<QQuickTextDocument*>(quickDocument);
    auto* document = quick ? quick->textDocument() : nullptr;
    if (!document || animations.isEmpty())
        return {};
    auto* layout = document->documentLayout();
    layout->documentSize();
    QVariantList result;
    for (auto block = document->begin(); block.isValid(); block = block.next()) {
        const auto* textLayout = block.layout();
        if (!textLayout)
            continue;
        const QPointF origin = layout->blockBoundingRect(block).topLeft();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat())
                continue;
            const auto format = fragment.charFormat().toImageFormat();
            const auto key = QUrl(format.name()).toString(QUrl::FullyEncoded);
            const auto presentation = animations.value(key);
            if (!presentation.isValid() || format.width() <= 0 || format.height() <= 0)
                continue;
            for (int offset = 0; offset < fragment.length(); ++offset) {
                const int position = fragment.position() + offset - block.position();
                const auto line = textLayout->lineForTextPosition(position);
                if (!line.isValid())
                    continue;
                const qreal x = qMin(line.cursorToX(position, QTextLine::Leading),
                                     line.cursorToX(position, QTextLine::Trailing));
                qreal top = line.ascent() - format.height();
                switch (format.verticalAlignment()) {
                case QTextCharFormat::AlignTop: top = 0; break;
                case QTextCharFormat::AlignMiddle:
                    top = (line.ascent() + line.descent() - format.height()) / 2;
                    break;
                case QTextCharFormat::AlignBottom:
                    top = line.ascent() + line.descent() - format.height();
                    break;
                default: break;
                }
                result.append(QVariantMap{
                    {"x", origin.x() + x}, {"y", origin.y() + line.y() + top},
                    {"width", format.width()}, {"height", format.height()},
                    {"presentation", presentation}});
            }
        }
    }
    return result;
}

bool MobileMarkdown::openLink(const QString& link) const
{
    const QUrl url(link, QUrl::StrictMode);
    // Explicit user gesture only, and no file:, javascript:, intent: etc.
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")))
        return false;
    return QDesktopServices::openUrl(url);
}

} // namespace Mattermost
