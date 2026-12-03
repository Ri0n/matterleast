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
#include <algorithm>

namespace Mattermost::ComposerMarkdown {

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
                 const QString& before, const QString& after)
{
    if (!validRange(text, start, end))
        return {};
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
        return wrap(text, start, end, QStringLiteral("**"), QStringLiteral("**"));
    if (command == QLatin1String("italic"))
        return wrap(text, start, end, QStringLiteral("_"), QStringLiteral("_"));
    if (command == QLatin1String("strike"))
        return wrap(text, start, end, QStringLiteral("~~"), QStringLiteral("~~"));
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

} // namespace Mattermost::ComposerMarkdown
