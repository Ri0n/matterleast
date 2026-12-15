#include "UserMentionLinkifier.h"

#include <algorithm>

#include <QPalette>
#include <QSet>
#include <QVector>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>


namespace Mattermost {
namespace UserMentionLinkifier {
namespace {

constexpr int UserMentionNameProperty = QTextFormat::UserProperty + 20;

const QRegularExpression& mentionExpression()
{
    static const QRegularExpression expression(
        QStringLiteral(R"((?<![A-Za-z0-9._-])@([A-Za-z0-9](?:[A-Za-z0-9._-]*[A-Za-z0-9_-])?))"));
    return expression;
}

const QRegularExpression& channelExpression()
{
    static const QRegularExpression expression(
        QStringLiteral(R"((?<![A-Za-z0-9_-])~([A-Za-z0-9][A-Za-z0-9_-]*))"));
    return expression;
}

QString channelHref(const QString& teamName, const QString& channelName)
{
    if (channelName.isEmpty())
        return {};
    if (teamName.isEmpty())
        return QStringLiteral("mattermost-channel:///") + channelName;
    return QStringLiteral("/") + teamName
        + QStringLiteral("/channels/") + channelName;
}

bool isSpecialMention(const QString& name)
{
    return name.compare(QStringLiteral("all"), Qt::CaseInsensitive) == 0
        || name.compare(QStringLiteral("channel"), Qt::CaseInsensitive) == 0
        || name.compare(QStringLiteral("here"), Qt::CaseInsensitive) == 0;
}

QString userMentionHref(const QString& username)
{
    return QStringLiteral("mattermost-user:///") + username;
}

QString groupMentionHref(const QString& groupId)
{
    return QStringLiteral("mattermost-group:///") + groupId;
}

bool rangeAlreadyLinkedOrCode(QTextDocument& document, int position, int length)
{
    QTextCursor cursor(&document);
    for (int i = 0; i < length; ++i) {
        // QTextCursor::charFormat() inspects the character before the cursor.
        // Include the first character and do not sample the preceding text.
        cursor.setPosition(position + i + 1);
        const QTextCharFormat format = cursor.charFormat();
        if (format.isAnchor() || format.fontFixedPitch()) {
            return true;
        }
    }
    return false;
}

QTextCharFormat clickableMentionFormat(const QPalette& palette, const QString& href)
{
    QTextCharFormat format;
    format.setAnchor(true);
    format.setAnchorHref(href);
    // Generated ~channel/@user links get the same URL tooltip as explicit
    // Markdown links, in chat messages and in both topic presentations.
    format.setToolTip(href);
    format.setForeground(palette.color(QPalette::Link));
    format.setFontUnderline(false);
    return format;
}

QTextCharFormat specialMentionFormat(const QPalette& palette)
{
    QTextCharFormat format;
    QColor background = palette.color(QPalette::Highlight);
    background.setAlphaF(std::min<qreal>(background.alphaF(), 0.45));
    format.setBackground(background);
    format.setForeground(palette.color(QPalette::Text));
    format.setFontUnderline(false);
    format.setAnchor(false);
    return format;
}

} // namespace

void linkifyWithPalette(QTextDocument& document, const QPalette& palette,
             const QHash<QString, QString>& groupMentionIds,
             const QString& teamName)
{
    enum class Kind { User, Group, Special, Channel };
    struct Replacement {
        int position = 0;
        int length = 0;
        QString value;
        Kind kind = Kind::User;
    };

    QList<Replacement> replacements;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const auto blockFormat = block.blockFormat();
        if (blockFormat.nonBreakableLines()
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
            || blockFormat.hasProperty(QTextFormat::BlockCodeFence)
            || blockFormat.hasProperty(QTextFormat::BlockCodeLanguage)
#endif
            )
            continue;
        const QString blockText = block.text();
        QRegularExpressionMatchIterator matches = mentionExpression().globalMatch(blockText);
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            const QString name = match.captured(1);
            const int position = block.position() + static_cast<int>(match.capturedStart(0));
            const int length = static_cast<int>(match.capturedLength(0));
            if (rangeAlreadyLinkedOrCode(document, position, length)) {
                continue;
            }

            if (isSpecialMention(name)) {
                replacements.push_back({position, length, {}, Kind::Special});
                continue;
            }
            const auto groupIt = groupMentionIds.constFind(name.toLower());
            if (groupIt != groupMentionIds.cend()) {
                replacements.push_back({position, length, groupIt.value(), Kind::Group});
                continue;
            }
            replacements.push_back({position, length, name, Kind::User});
        }

        {
            QRegularExpressionMatchIterator channelMatches =
                channelExpression().globalMatch(blockText);
            while (channelMatches.hasNext()) {
                const QRegularExpressionMatch match = channelMatches.next();
                const QString name = match.captured(1);
                const int position = block.position()
                    + static_cast<int>(match.capturedStart(0));
                const int length = static_cast<int>(match.capturedLength(0));
                if (!rangeAlreadyLinkedOrCode(document, position, length)) {
                    replacements.push_back({position, length, name, Kind::Channel});
                }
            }
        }
    }

    std::sort(replacements.begin(), replacements.end(),
              [](const Replacement& lhs, const Replacement& rhs) {
        return lhs.position > rhs.position;
    });

    for (const Replacement& replacement : replacements) {
        QTextCursor cursor(&document);
        cursor.setPosition(replacement.position);
        cursor.setPosition(replacement.position + replacement.length,
                           QTextCursor::KeepAnchor);
        switch (replacement.kind) {
        case Kind::Special:
            cursor.mergeCharFormat(specialMentionFormat(palette));
            break;
        case Kind::Group:
            cursor.mergeCharFormat(clickableMentionFormat(
                palette, groupMentionHref(replacement.value)));
            break;
        case Kind::User: {
            auto format = clickableMentionFormat(palette, userMentionHref(replacement.value));
            format.setProperty(UserMentionNameProperty, replacement.value.toLower());
            cursor.mergeCharFormat(format);
            break;
        }
        case Kind::Channel:
            cursor.mergeCharFormat(clickableMentionFormat(
                palette, channelHref(teamName, replacement.value)));
            break;
        }
    }
}

QStringList userMentions(const QTextDocument& document)
{
    QSet<QString> names;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto name = it.fragment().charFormat().stringProperty(UserMentionNameProperty);
            if (!name.isEmpty())
                names.insert(name);
        }
    }
    return names.values();
}

bool setUserDisplayName(QTextDocument& document, const QString& username,
                        const QString& displayName)
{
    if (username.isEmpty() || displayName.isEmpty())
        return false;
    struct Range { int start; int length; QTextCharFormat format; };
    QVector<Range> ranges;
    const auto key = username.toLower();
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (fragment.charFormat().stringProperty(UserMentionNameProperty) != key)
                continue;
            if (!ranges.isEmpty() && ranges.back().start + ranges.back().length == fragment.position())
                ranges.back().length += fragment.length();
            else
                ranges.append({fragment.position(), fragment.length(), fragment.charFormat()});
        }
    }
    const QString label = QLatin1Char('@') + displayName;
    bool changed = false;
    for (auto it = ranges.crbegin(); it != ranges.crend(); ++it) {
        QTextCursor cursor(&document);
        cursor.setPosition(it->start);
        cursor.setPosition(it->start + it->length, QTextCursor::KeepAnchor);
        if (cursor.selectedText() == label)
            continue;
        cursor.insertText(label, it->format);
        changed = true;
    }
    return changed;
}

QString linkifyHtmlTextSegment(
    const QString& text,
    const QHash<QString, QString>& groupMentionIds)
{
    QString result;
    int position = 0;
    QRegularExpressionMatchIterator matches = mentionExpression().globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const QString name = match.captured(1);
        if (isSpecialMention(name)) {
            continue;
        }

        result += text.mid(position, static_cast<int>(match.capturedStart(0)) - position);
        const QString mention = match.captured(0);
        const auto groupIt = groupMentionIds.constFind(name.toLower());
        const QString href = groupIt == groupMentionIds.cend()
            ? userMentionHref(name) : groupMentionHref(groupIt.value());
        result += QStringLiteral("<a href=\"") + href
            + QStringLiteral("\" style=\"text-decoration:none\">") + mention
            + QStringLiteral("</a>");
        position = static_cast<int>(match.capturedEnd(0));
    }
    result += text.mid(position);
    return result;
}

QString linkifyHtml(const QString& html,
                    const QHash<QString, QString>& groupMentionIds)
{
    QString result;
    result.reserve(html.size() + 32);

    int position = 0;
    int anchorDepth = 0;
    while (position < html.size()) {
        const int tagStart = html.indexOf(QLatin1Char('<'), position);
        const int textEnd = tagStart < 0 ? html.size() : tagStart;
        const QString text = html.mid(position, textEnd - position);
        result += anchorDepth == 0 ? linkifyHtmlTextSegment(text, groupMentionIds) : text;

        if (tagStart < 0) {
            break;
        }
        const int tagEnd = html.indexOf(QLatin1Char('>'), tagStart + 1);
        if (tagEnd < 0) {
            result += html.mid(tagStart);
            break;
        }

        const QString tag = html.mid(tagStart, tagEnd - tagStart + 1);
        const QString lower = tag.toLower();
        if (lower.startsWith(QStringLiteral("<a ")) || lower == QStringLiteral("<a>")) {
            ++anchorDepth;
        } else if (lower.startsWith(QStringLiteral("</a")) && anchorDepth > 0) {
            --anchorDepth;
        }
        result += tag;
        position = tagEnd + 1;
    }
    return result;
}

} // namespace UserMentionLinkifier
} // namespace Mattermost
