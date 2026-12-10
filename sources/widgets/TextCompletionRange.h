// Copyright 2026 Sergei Ilinykh
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <QString>
#include <QStringList>

namespace Mattermost {
struct TextCompletionRange {
    int ruleIndex = -1;
    int queryStart = -1;
    int queryEnd = -1;
    QString query;
    bool valid() const { return ruleIndex >= 0 && queryStart >= 0 && queryEnd >= queryStart; }
};

inline TextCompletionRange textCompletionRange(const QString& text, int cursor,
                                               const QStringList& prefixes)
{
    if (cursor < 0 || cursor > text.size())
        return {};
    int start = cursor;
    while (start > 0 && !text.at(start - 1).isSpace())
        --start;
    const auto typed = text.mid(start, cursor - start);
    const int exclusion = typed.startsWith(QLatin1Char('-')) ? 1 : 0;
    const auto token = typed.mid(exclusion);
    for (int i = 0; i < prefixes.size(); ++i) {
        const auto& prefix = prefixes.at(i);
        if (prefix.isEmpty() || !token.startsWith(prefix, Qt::CaseInsensitive))
            continue;
        const int offset = exclusion + int(prefix.size());
        int end = cursor;
        if (prefix == QLatin1String(":")) {
            const auto isNameChar = [](QChar ch) {
                return (ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
                    || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
                    || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
                    || ch == QLatin1Char('_') || ch == QLatin1Char('-') || ch == QLatin1Char('+');
            };
            const QString query = typed.mid(offset);
            if (exclusion || query.isEmpty())
                continue;
            bool valid = true;
            for (const auto ch : query)
                if (!isNameChar(ch)) { valid = false; break; }
            if (!valid)
                continue;
            while (end < text.size() && isNameChar(text.at(end)))
                ++end;
            if (end < text.size() && text.at(end) == QLatin1Char(':'))
                ++end;
            return {i, start + offset, end, query};
        }
        while (end < text.size() && !text.at(end).isSpace())
            ++end;
        return {i, start + offset, end, typed.mid(offset)};
    }
    return {};
}
inline bool textCompletionMatches(const QString& label, const QString& detail,
                                  const QStringList& filterKeys, const QString& query)
{
    if (query.isEmpty() || label.contains(query, Qt::CaseInsensitive)
        || detail.contains(query, Qt::CaseInsensitive))
        return true;
    for (const auto& key : filterKeys) {
        if (key.contains(query, Qt::CaseInsensitive))
            return true;
    }
    return false;
}
} // namespace Mattermost
