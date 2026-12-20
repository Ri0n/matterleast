// SPDX-License-Identifier: MIT
#pragma once

#include <QTextBoundaryFinder>
#include <QRegularExpression>
#include "EmojiInfo.h"
#include "EmojiRegistry.h"

namespace Mattermost {
inline const QRegularExpression& namedEmojiExpression()
{
    static const QRegularExpression expression(QStringLiteral(R"(:([^:\s]+):)"));
    return expression;
}

inline bool isEmojiOnlyMessage(const QString& message, EmojiRegistry* registry)
{
    if (message.trimmed().isEmpty()) {
        return false;
    }

    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, message);
    bool foundEmoji = false;
    int position = 0;

    while (position < message.size()) {
        if (message.at(position).isSpace()) {
            ++position;
            continue;
        }

        if (message.at(position) == QLatin1Char(':')) {
            const int end = message.indexOf(QLatin1Char(':'), position + 1);
            if (end > position + 1) {
                const QString name = message.mid(position + 1, end - position - 1);
                const auto emoji = registry
                    ? registry->resolveByName(name)
                    : EmojiInfo::resolveBuiltInByName(name);
                if (emoji) {
                    foundEmoji = true;
                    position = end + 1;
                    continue;
                }
            }
        }

        finder.setPosition(position);
        const int end = finder.toNextBoundary();
        if (end <= position) {
            return false;
        }

        if (EmojiInfo::builtInNameForUnicode(message.mid(position, end - position)).isEmpty()) {
            return false;
        }
        foundEmoji = true;
        position = end;
    }

    return foundEmoji;
}

} // namespace Mattermost
