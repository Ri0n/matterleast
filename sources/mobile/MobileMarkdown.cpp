// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileMarkdown.h"

#include <QDesktopServices>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextDocumentFragment>
#include <QHash>
#include <QSet>
#include <QUrl>
#include <QVector>

#include "chat-area/post/MessageFormatter.h"

namespace Mattermost {

QString MobileMarkdown::render(const QString& message, const QFont& font,
                               const QColor& textColor, const QColor& linkColor) const
{
    return project(message, {}, font, textColor, linkColor).value(QStringLiteral("html")).toString();
}

QVariantMap MobileMarkdown::project(const QString& message, const QVariantList& media,
                                    const QFont& font, const QColor& textColor,
                                    const QColor& linkColor) const
{
    QTextDocument document;
    document.setDefaultFont(font);
    MessageFormatter::buildMarkdownDocument(document, message, nullptr, textColor);

    QHash<QString, int> allowed;
    for (int index = 0; index < media.size(); ++index) {
        const auto file = media.at(index).toMap();
        const auto id = file.value(QStringLiteral("id")).toString();
        if (!id.isEmpty() && !file.value(QStringLiteral("video")).toBool())
            allowed.insert(id, index);
    }
    // Inspect the parsed document, never regex-match Markdown code examples.
    // All other image sources become alt text; no RichText item sees an img
    // URL, including URLs which happen to look like local Mattermost files.
    struct Image { int position; int length; QString label; int mediaIndex; };
    QVector<Image> images;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid() || !fragment.charFormat().isImageFormat())
                continue;
            const auto format = fragment.charFormat().toImageFormat();
            const auto id = MessageFormatter::attachmentFileIdForImageSource(format.name());
            const auto alt = format.stringProperty(QTextFormat::ImageAltText);
            images.append({fragment.position(), fragment.length(),
                           alt.isEmpty() ? tr("[Image]") : alt, allowed.value(id, -1)});
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        if (it->mediaIndex >= 0)
            continue;
        QTextCursor cursor(&document);
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        cursor.insertText(it->label, QTextCharFormat());
    }

    QVector<QPair<int, int>> links;
    QVector<QPair<int, int>> inlineImages;
    QSet<int> inlineIndices;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid())
                continue;
            const auto format = fragment.charFormat();
            if (format.isAnchor())
                links.append({fragment.position(), fragment.length()});
            if (format.isImageFormat()) {
                const int index = allowed.value(MessageFormatter::attachmentFileIdForImageSource(
                    format.toImageFormat().name()), -1);
                if (index >= 0) {
                    for (int offset = 0; offset < fragment.length(); ++offset)
                        inlineImages.append({fragment.position() + offset, index});
                    inlineIndices.insert(index);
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
    for (int index = 0; index < media.size(); ++index)
        if (!inlineIndices.contains(index))
            remaining.append(index);
    if (inlineImages.isEmpty())
        return {{"html", document.toHtml()}, {"parts", QVariantList{}}, {"remaining", remaining}};

    // Fragment selection across a QTextTable can include more structure
    // than the requested character range. Remove even authorized image
    // objects before serializing any fragment, keeping UTF-16 positions.
    for (auto it = inlineImages.crbegin(); it != inlineImages.crend(); ++it) {
        QTextCursor cursor(&document);
        cursor.setPosition(it->first);
        cursor.setPosition(it->first + 1, QTextCursor::KeepAnchor);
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
        addText(start, image.first);
        parts.append(QVariantMap{{"mediaIndex", image.second}});
        start = image.first + 1;
    }
    addText(start, document.characterCount() - 1);
    return {{"html", QString()}, {"parts", parts}, {"remaining", remaining}};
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
