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
inline QString nameForAlias(const QString& alias)
{
    struct Entry { const char* alias; const char* name; };
    static constexpr Entry entries[] = {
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

} // namespace Mattermost::ClassicSmiley
