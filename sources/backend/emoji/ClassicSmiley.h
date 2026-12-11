// Copyright 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QString>
#include <QVector>
#include <QRegularExpression>

namespace Mattermost::ClassicSmiley {

struct Match {
    int start = -1;
    int length = 0;
    QString name;
    bool valid() const { return start >= 0; }
};

// Match the official Mattermost emoticon names. The registry supplies
// presentation; the mapping itself has no account or frontend dependency.
struct Entry { const char* alias; const char* name; };
inline constexpr Entry entries[] = {
        {":)", "slightly_smiling_face"}, {":-)", "slightly_smiling_face"},
        {";)", "wink"}, {";-)", "wink"}, {":o", "open_mouth"}, {":-o", "scream"},
        {":]", "smirk"}, {":-]", "smirk"}, {":d", "smile"}, {":-d", "smile"},
        {"x-d", "stuck_out_tongue_closed_eyes"}, {":p", "stuck_out_tongue"},
        {":-p", "stuck_out_tongue"}, {":@", "rage"}, {":-@", "rage"},
        {":[", "rage"}, {":-[", "rage"}, {":(", "slightly_frowning_face"},
        {":-(", "slightly_frowning_face"}, {":'(", "cry"}, {":'-(", "cry"},
        {":\x60(", "cry"}, {":\x60-(", "cry"}, {":/", "confused"},
        {":-/", "confused"}, {":s", "confounded"}, {":-s", "confounded"},
        {":|", "neutral_face"}, {":-|", "neutral_face"}, {":$", "flushed"},
        {":-$", "flushed"}, {":-x", "mask"}, {"<3", "heart"}, {"</3", "broken_heart"},
};
inline QString nameForAlias(const QString& alias)
{
    QString normalized = alias.toLower();
    normalized.replace(QChar(0x2019), QLatin1Char('\''));
    for (const auto& entry : entries)
        if (normalized == QLatin1String(entry.alias))
            return QString::fromLatin1(entry.name);
    return {};
}

inline QVector<Match> matches(const QString& text)
{
    // Conservative boundaries keep paths, identifiers and named shortcodes
    // intact; a leading backslash suppresses conversion.
    static const QRegularExpression expression(
        QStringLiteral(R"rx((?<![\w\\:/])(?:[:;]-?\)|:-?[\](@\[\/|$dops]|:-x|:['\x{60}\x{2019}]-?\(|x-d|</?3)(?![\w:/]))rx"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    QVector<Match> result;
    auto iterator = expression.globalMatch(text);
    while (iterator.hasNext()) {
        const auto match = iterator.next();
        const auto name = nameForAlias(match.captured());
        if (!name.isEmpty())
            result.append({int(match.capturedStart()), int(match.capturedLength()), name});
    }
    return result;
}

// The caller owns Markdown context and undo state. Inspect only a completed
// alias and its boundary, not an arbitrarily long draft.
inline Match completed(const QString& text, int cursor)
{
    if (cursor < 0 || cursor > text.size())
        return {};
    const int from = qMax(0, cursor - 5);
    const auto suffix = text.mid(from, cursor - from);
    for (const auto& candidate : matches(suffix))
        if (candidate.start + candidate.length == suffix.size()
            && (candidate.start > 0 || from == 0))
            return {from + candidate.start, candidate.length, candidate.name};
    return {};
}

// Be conservative in the raw Markdown editor: unfinished code spans/fences
// must be protected too. Only inspect this context after a possible alias.
inline bool protectedContext(const QString& text, int position)
{
    int inlineTicks = 0;
    int fenceLength = 0;
    QChar fence;
    int lineStart = 0;
    while (lineStart <= position) {
        int lineEnd = text.indexOf(QLatin1Char('\n'), lineStart);
        if (lineEnd < 0)
            lineEnd = int(text.size());
        int content = lineStart;
        while (content < lineEnd && text.at(content) == QLatin1Char(' '))
            ++content;
        const bool indented = content - lineStart >= 4
            || (content < lineEnd && text.at(content) == QLatin1Char('\t'));
        // Markdown block quotes may contain their own code fences.
        while (content < lineEnd && text.at(content) == QLatin1Char('>')) {
            ++content;
            if (content < lineEnd && text.at(content) == QLatin1Char(' '))
                ++content;
        }
        const QChar first = content < lineEnd ? text.at(content) : QChar();
        int run = 0;
        if (first == QLatin1Char('\x60') || first == QLatin1Char('~'))
            while (content + run < lineEnd && text.at(content + run) == first)
                ++run;
        if (fenceLength) {
            if (first == fence && run >= fenceLength
                && text.mid(content + run, lineEnd - content - run).trimmed().isEmpty()) {
                if (position <= lineEnd)
                    return true;
                fenceLength = 0;
            }
        } else if (!inlineTicks && !indented && run >= 3) {
            fence = first;
            fenceLength = run;
            if (position <= lineEnd)
                return true;
        } else if (!indented) {
            for (int i = content; i < qMin(position, lineEnd);) {
                if (text.at(i) == QLatin1Char('\\') && !inlineTicks) {
                    i += 2;
                    continue;
                }
                if (text.at(i) != QLatin1Char('\x60')) {
                    ++i;
                    continue;
                }
                int ticks = 1;
                while (i + ticks < lineEnd && text.at(i + ticks) == QLatin1Char('\x60'))
                    ++ticks;
                if (!inlineTicks)
                    inlineTicks = ticks;
                else if (inlineTicks == ticks)
                    inlineTicks = 0;
                i += ticks;
            }
        }
        if (position <= lineEnd)
            return indented || fenceLength || inlineTicks;
        lineStart = lineEnd + 1;
    }
    return false;
}

// Punctuation-only smileys can be converted immediately. Letter endings,
// slash and pipe can start shortcodes, URLs or Markdown table cells; wait for
// a typed space for those aliases so autocomplete remains usable.
inline Match typed(const QString& text, int cursor, QChar character)
{
    const bool boundary = character == QLatin1Char(' ');
    const int end = cursor - (boundary ? 1 : 0);
    if (end < 0 || cursor > text.size())
        return {};
    if (!boundary && character != QLatin1Char(')') && character != QLatin1Char('(')
        && character != QLatin1Char(']') && character != QLatin1Char('3'))
        return {};
    const auto match = completed(text, end);
    if (!match.valid() || (end < text.size() && !text.at(end).isSpace())
        || protectedContext(text, match.start))
        return {};
    // Match a whole whitespace-delimited token, not part of a URL, a
    // Markdown link destination or other punctuation sequence.
    if (match.start > 0 && !text.at(match.start - 1).isSpace())
        return {};
    return match;
}

// Restored drafts only contain canonical Markdown. Redisplay classic built-in
// names as glyphs, leaving native Unicode, unknown names, code and URLs alone.
inline QVector<Match> shortcodes(const QString& text)
{
    static const QRegularExpression expression(
        QStringLiteral(R"rx((?<![\\:/]):([a-z_]+):)rx"));
    QVector<Match> result;
    auto iterator = expression.globalMatch(text);
    while (iterator.hasNext()) {
        const auto match = iterator.next();
        const QString name = match.captured(1);
        bool known = false;
        for (const auto& entry : entries) {
            if (name == QLatin1String(entry.name)) {
                known = true;
                break;
            }
        }
        const int start = int(match.capturedStart());
        if (!known || protectedContext(text, start))
            continue;
        int tokenStart = start;
        int tokenEnd = start + int(match.capturedLength());
        while (tokenStart > 0 && !text.at(tokenStart - 1).isSpace())
            --tokenStart;
        while (tokenEnd < text.size() && !text.at(tokenEnd).isSpace())
            ++tokenEnd;
        const auto token = text.mid(tokenStart, tokenEnd - tokenStart);
        if (token.contains(QLatin1String("://")) || token.contains(QLatin1String("](")))
            continue;
        result.append({start, int(match.capturedLength()), name});
    }
    return result;
}

} // namespace Mattermost::ClassicSmiley
