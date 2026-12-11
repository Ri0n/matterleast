// Copyright 2021, 2022 Lyubomir Filipov
// Copyright 2026 Sergei Ilinykh
//
// This file is part of MatterLeast.
//
// MatterLeast is free software: you can redistribute it and/or modify
// it under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
#pragma once

#include <QString>
#include <QStringList>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>

namespace Mattermost::ComposerMarkdown {

inline QString italicMarker() { return QStringLiteral("*"); }

// All positions are UTF-16 offsets, matching QTextCursor and Quick TextEdit.
// A replacement describes a single semantic edit, independent of the editor.
struct Edit {
    int start = -1;
    int end = -1;
    QString replacement;
    int selectionStart = 0;
    int selectionEnd = 0;
    bool valid() const { return start >= 0 && end >= start; }
};

inline bool validRange(const QString& text, int start, int end)
{
    const auto boundary = [&text](int pos) {
        return pos == 0 || pos == text.size()
            || !(text.at(pos).isLowSurrogate() && text.at(pos - 1).isHighSurrogate());
    };
    return start >= 0 && start <= end && end <= text.size()
        && boundary(start) && boundary(end);
}

inline Edit wrap(const QString& text, int start, int end,
                 const QString& before, const QString& after,
                 bool trimWhitespace = false)
{
    if (!validRange(text, start, end))
        return {};
    // Emphasis delimiters cannot open or close against whitespace. Leave
    // the original whitespace outside the edit; code spans are different.
    if (trimWhitespace && start != end) {
        while (start < end && text.at(start).isSpace())
            ++start;
        while (end > start && text.at(end - 1).isSpace())
            --end;
        if (start == end)
            return {};
    }
    const int selectedStart = start + int(before.size());
    return {start, end, before + text.mid(start, end - start) + after,
            selectedStart, selectedStart + end - start};
}

inline Edit prefixLines(const QString& text, int start, int end,
                        const QString& prefix, bool numbered = false)
{
    if (!validRange(text, start, end))
        return {};
    const int lineStart = start == 0 ? 0 : int(text.lastIndexOf(QLatin1Char('\n'), start - 1)) + 1;
    int lineEnd = text.indexOf(QLatin1Char('\n'), end);
    if (lineEnd < 0)
        lineEnd = int(text.size());
    QStringList lines = text.mid(lineStart, lineEnd - lineStart).split(QLatin1Char('\n'));
    for (int index = 0; index < lines.size(); ++index)
        lines[index].prepend(numbered ? QString::number(index + 1) + QStringLiteral(". ") : prefix);
    const QString replacement = lines.join(QLatin1Char('\n'));
    const int cursor = lineStart + int(replacement.size());
    return {lineStart, lineEnd, replacement, cursor, cursor};
}

inline Edit format(const QString& text, int start, int end, const QString& command)
{
    if (command == QLatin1String("bold"))
        return wrap(text, start, end, QStringLiteral("**"), QStringLiteral("**"), true);
    if (command == QLatin1String("italic"))
        return wrap(text, start, end, italicMarker(), italicMarker(), true);
    if (command == QLatin1String("strike"))
        return wrap(text, start, end, QStringLiteral("~~"), QStringLiteral("~~"), true);
    if (command == QLatin1String("code"))
        return wrap(text, start, end, QStringLiteral("`"), QStringLiteral("`"));
    if (command == QLatin1String("block"))
        return wrap(text, start, end, QStringLiteral("```\n"), QStringLiteral("\n```"));
    if (command == QLatin1String("quote"))
        return prefixLines(text, start, end, QStringLiteral("> "));
    if (command == QLatin1String("bullet"))
        return prefixLines(text, start, end, QStringLiteral("- "));
    if (command == QLatin1String("number"))
        return prefixLines(text, start, end, {}, true);
    return {};
}

struct MarkdownLinkMatch {
    int start = -1;
    int end = -1;
    QString label;
    QString url;

    bool isValid() const { return start >= 0 && end > start; }
};

inline QString escapedMarkdownLinkLabel(QString label)
{
    label.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    label.replace(QLatin1Char('['), QStringLiteral("\\["));
    label.replace(QLatin1Char(']'), QStringLiteral("\\]"));
    return label;
}

inline QString unescapedMarkdownLinkLabel(const QString& label)
{
    QString unescaped;
    unescaped.reserve(label.size());
    for (int i = 0; i < label.size(); ++i) {
        if (label.at(i) == QLatin1Char('\\') && i + 1 < label.size()
            && (label.at(i + 1) == QLatin1Char('\\')
                || label.at(i + 1) == QLatin1Char('[')
                || label.at(i + 1) == QLatin1Char(']'))) {
            ++i;
        }
        unescaped.append(label.at(i));
    }
    return unescaped;
}

inline MarkdownLinkMatch markdownLinkAt(const QString& text,
                                 int selectionStart,
                                 int selectionEnd)
{
    static const QRegularExpression expression(
        QStringLiteral(R"(\[((?:\\.|[^\]\\\n])*)\]\((https?://[^)\s]+)\))"),
        QRegularExpression::CaseInsensitiveOption);

    auto matches = expression.globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const int start = match.capturedStart(0);
        const int end = match.capturedEnd(0);
        const bool intersects = selectionStart == selectionEnd
            ? selectionStart >= start && selectionStart <= end
            : selectionStart < end && selectionEnd > start;
        if (!intersects) {
            continue;
        }

        return MarkdownLinkMatch {
            start,
            end,
            unescapedMarkdownLinkLabel(match.captured(1)),
            match.captured(2),
        };
    }
    return {};
}

inline QString linkMarkdown(QString label, const QString& url)
{
    if (label.isEmpty())
        label = url;
    label.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return QStringLiteral("[%1](%2)").arg(escapedMarkdownLinkLabel(label), url);
}

} // namespace Mattermost::ComposerMarkdown
