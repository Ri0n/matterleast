// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileMarkdown.h"

#include <QDesktopServices>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QUrl>
#include <QVector>

#include "chat-area/post/MessageFormatter.h"

namespace Mattermost {

QString MobileMarkdown::render(const QString& message, const QFont& font,
                               const QColor& textColor, const QColor& linkColor) const
{
    QTextDocument document;
    document.setDefaultFont(font);
    MessageFormatter::buildMarkdownDocument(document, message, nullptr, textColor);

    // The mobile attachment pipeline is not ready. Never let QML RichText
    // fetch arbitrary URLs or read local files just by displaying a post.
    // Preserve the alt label instead; the shared formatter has disabled HTML.
    struct Image { int position; int length; QString label; };
    QVector<Image> images;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid())
                continue;
            const auto format = fragment.charFormat();
            if (format.isImageFormat()) {
                const auto alt = format.stringProperty(QTextFormat::ImageAltText);
                images.append({fragment.position(), fragment.length(),
                               alt.isEmpty() ? tr("[Image]") : alt});
            }
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        QTextCursor cursor(&document);
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        cursor.insertText(it->label, QTextCharFormat());
    }

    QVector<QPair<int, int>> links;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (fragment.isValid() && fragment.charFormat().isAnchor())
                links.append({fragment.position(), fragment.length()});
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
    return document.toHtml();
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
