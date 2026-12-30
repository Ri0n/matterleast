#include "MessageFormatter.h"
#include "navigation/HashtagLink.h"

#include <algorithm>
#include <memory>

#include <QFontDatabase>
#include <QFontMetricsF>
#include <QTextList>
#include <QGuiApplication>
#include <QPalette>
#include <QVector>
#include <QUrl>

#include <QTextBlock>
#include <QTextBoundaryFinder>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFormat>

#include "backend/emoji/EmojiInfo.h"
#include "backend/emoji/ClassicSmiley.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include "backend/emoji/EmojiRegistry.h"
#include "backend/emoji/EmojiMessagePolicy.h"

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
#include <QRegularExpression>
#include <QTextFragment>
#endif

namespace Mattermost {
namespace MessageFormatter {

QString attachmentFileIdForImageSource(const QString& source)
{
    const QUrl url(source);
    const QString path = url.path();
    const QString prefix = QStringLiteral("/api/v4/files/");
    if (!path.startsWith(prefix)) {
        return {};
    }

    const QString fileId = path.mid(prefix.size());
    if (fileId.isEmpty() || fileId.contains(QLatin1Char('/'))) {
        return {};
    }
    return fileId;
}


#if QT_VERSION < QT_VERSION_CHECK(5, 14, 0)
static void replaceEmojis(QString& text, EmojiRegistry* registry)
{
    int emojiStart = 0;
    int emojiEnd = 0;

    do {
        emojiStart = text.indexOf(':', emojiEnd);
        if (emojiStart == -1) {
            break;
        }

        emojiEnd = text.indexOf(':', emojiStart + 1);
        if (emojiEnd == -1) {
            break;
        }

        if (emojiEnd - emojiStart == 1) {
            ++emojiEnd;
            continue;
        }

        const int emojiNameSize = emojiEnd - emojiStart - 1;
        const QString emojiName = text.mid(emojiStart + 1, emojiNameSize);
        const auto emoji = registry
            ? registry->resolveByName(emojiName)
            : EmojiInfo::resolveBuiltInByName(emojiName);
        if (!emoji) {
            ++emojiEnd;
            continue;
        }

        text.replace(emojiStart, emojiNameSize + 2, emoji->unicodeString);
        emojiEnd = emojiStart + emoji->unicodeString.size();
    } while (emojiStart != -1);
}
#endif

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
namespace {

struct EmojiReplacement {
    int position = 0;
    int length = 0;
    Emoji emoji;
    QString shortcode;
};

struct LinkReplacement {
    int position = 0;
    int length = 0;
    QString href;
    int trailingLength = 0;
};

bool isEscaped(const QString& text, int position)
{
    int backslashCount = 0;
    for (int i = position - 1; i >= 0 && text.at(i) == QLatin1Char('\\'); --i) {
        ++backslashCount;
    }
    return (backslashCount % 2) != 0;
}

int backtickRunLength(const QString& text, int position)
{
    int length = 0;
    while (position + length < text.size() && text.at(position + length) == QLatin1Char('`')) {
        ++length;
    }
    return length;
}

int longestBacktickRun(const QString& text)
{
    int longest = 0;
    for (int i = 0; i < text.size();) {
        if (text.at(i) != QLatin1Char('`')) {
            ++i;
            continue;
        }
        const int length = backtickRunLength(text, i);
        longest = std::max(longest, length);
        i += length;
    }
    return longest;
}

int fencedBlockEnd(const QString& text, int lineStart)
{
    if (lineStart != 0 && text.at(lineStart - 1) != QLatin1Char('\n')) {
        return -1;
    }

    int fenceStart = lineStart;
    int leadingSpaces = 0;
    while (fenceStart < text.size() && leadingSpaces < 3 && text.at(fenceStart) == QLatin1Char(' ')) {
        ++fenceStart;
        ++leadingSpaces;
    }
    if (fenceStart >= text.size()) {
        return -1;
    }

    const QChar fenceCharacter = text.at(fenceStart);
    if (fenceCharacter != QLatin1Char('`') && fenceCharacter != QLatin1Char('~')) {
        return -1;
    }

    int fenceLength = 0;
    while (fenceStart + fenceLength < text.size()
           && text.at(fenceStart + fenceLength) == fenceCharacter) {
        ++fenceLength;
    }
    if (fenceLength < 3) {
        return -1;
    }

    int nextLineStart = text.indexOf(QLatin1Char('\n'), fenceStart + fenceLength);
    if (nextLineStart == -1) {
        return text.size();
    }
    ++nextLineStart;

    while (nextLineStart < text.size()) {
        int candidate = nextLineStart;
        int closingLeadingSpaces = 0;
        while (candidate < text.size() && closingLeadingSpaces < 3
               && text.at(candidate) == QLatin1Char(' ')) {
            ++candidate;
            ++closingLeadingSpaces;
        }

        int closingLength = 0;
        while (candidate + closingLength < text.size()
               && text.at(candidate + closingLength) == fenceCharacter) {
            ++closingLength;
        }

        if (closingLength >= fenceLength) {
            const int lineEnd = text.indexOf(QLatin1Char('\n'), candidate + closingLength);
            const int contentEnd = lineEnd == -1 ? text.size() : lineEnd;
            bool onlyWhitespaceAfterFence = true;
            for (int i = candidate + closingLength; i < contentEnd; ++i) {
                if (text.at(i) != QLatin1Char(' ') && text.at(i) != QLatin1Char('\t')) {
                    onlyWhitespaceAfterFence = false;
                    break;
                }
            }
            if (onlyWhitespaceAfterFence) {
                return lineEnd == -1 ? text.size() : lineEnd + 1;
            }
        }

        const int lineEnd = text.indexOf(QLatin1Char('\n'), nextLineStart);
        if (lineEnd == -1) {
            break;
        }
        nextLineStart = lineEnd + 1;
    }

    // An unclosed Markdown fence owns the rest of the document. Keep it
    // untouched instead of trying to reinterpret backticks inside its body.
    return text.size();
}

// Some chat clients paste ordered-list markers as inline code. Recognize
// only a consecutive run starting at 1, not an isolated code literal.
QString normalizeQuotedListMarkers(const QString& text)
{
    static const QRegularExpression marker(QStringLiteral(R"(^`([1-9][0-9]{0,8})\.`[ \t]+)"));
    struct Item { int line; int length; QString number; };
    QVector<Item> items;
    QStringList lines = text.split(QLatin1Char('\n'));
    int offset = 0;
    int fenceEnd = -1;
    const auto flush = [&] {
        if (items.size() >= 2) {
            for (int i = 0; i < items.size(); ++i) {
                const auto& item = items.at(i);
                const QString prefix = item.number + QStringLiteral(". ");
                lines[item.line].replace(0, item.length, prefix);
                // Paragraphs and sublists between two numbered items belong
                // to the previous item. Indent without changing their text.
                if (i + 1 < items.size()) {
                    for (int j = item.line + 1; j < items.at(i + 1).line; ++j) {
                        if (lines.at(j).trimmed().isEmpty())
                            continue;
                        int spaces = 0;
                        while (spaces < lines.at(j).size() && lines.at(j).at(spaces) == QLatin1Char(' '))
                            ++spaces;
                        if (spaces < prefix.size())
                            lines[j].prepend(QString(prefix.size() - spaces, QLatin1Char(' ')));
                    }
                }
            }
        }
        items.clear();
    };
    for (int i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i);
        if (offset >= fenceEnd) {
            fenceEnd = fencedBlockEnd(text, offset);
            if (fenceEnd != -1)
                flush();
        }
        if (fenceEnd == -1 || offset >= fenceEnd) {
            const auto match = marker.match(line);
            if (match.hasMatch()) {
                const QString number = match.captured(1);
                if (number.toInt() == 1) {
                    flush();
                    items.append({i, int(match.capturedLength()), number});
                } else if (!items.isEmpty() && number.toInt() == items.size() + 1) {
                    items.append({i, int(match.capturedLength()), number});
                } else {
                    flush();
                }
            }
        }
        offset += line.size() + 1;
    }
    flush();
    return lines.join(QLatin1Char('\n'));
}

bool startsMarkdownBlock(const QString& line)
{
    static const QRegularExpression blockStart(
        QStringLiteral(
            R"(^\s*(?:(?:[-+*]|\d{1,9}[.)])(?:\s+|$)|>(?:\s+|$)|#{1,6}(?:\s+|$)))"));
    static const QRegularExpression setextOrRule(
        QStringLiteral(R"(^\s*(?:={3,}|-{3,}|_{3,})\s*$)"));

    if (line.isEmpty()) {
        return true;
    }
    if (line.startsWith(QStringLiteral("    ")) || line.startsWith(QLatin1Char('\t'))) {
        return true;
    }
    return blockStart.match(line).hasMatch()
        || setextOrRule.match(line).hasMatch();
}

int quoteDepth(const QString& line, QString& content)
{
    int position = 0;
    while (position < line.size() && position < 3
           && line.at(position) == QLatin1Char(' ')) {
        ++position;
    }

    int depth = 0;
    while (position < line.size() && line.at(position) == QLatin1Char('>')) {
        ++depth;
        ++position;
        if (position < line.size() && line.at(position) == QLatin1Char(' ')) {
            ++position;
        }
    }

    content = depth > 0 ? line.mid(position) : QString();
    return depth;
}

bool containsUnescapedPipe(const QString& line)
{
    for (int i = 0; i < line.size(); ++i) {
        if (line.at(i) == QLatin1Char('|') && !isEscaped(line, i)) {
            return true;
        }
    }
    return false;
}

bool isTableDelimiter(const QString& line)
{
    static const QRegularExpression delimiter(
        QStringLiteral(
            R"(^\s*\|?\s*:?-{3,}:?\s*(?:\|\s*:?-{3,}:?\s*)+\|?\s*$)"));
    return delimiter.match(line).hasMatch();
}

QString preserveUserLineBreaks(const QString& text)
{
    QString result;
    result.reserve(text.size() + text.count(QLatin1Char('\n')) * 2);

    bool inTable = false;
    int position = 0;
    while (position < text.size()) {
        const int fenceEnd = fencedBlockEnd(text, position);
        if (fenceEnd != -1) {
            result += text.mid(position, fenceEnd - position);
            position = fenceEnd;
            // The closing fence owns its newline. Preserve one additional
            // blank line as a separate, whitespace-only paragraph. Prefixing
            // the next line instead would break headings, lists and fences.
            int next = position;
            bool hasBlankLine = false;
            while (next < text.size() && text.at(next).isSpace()) {
                if (text.at(next) == QLatin1Char('\n'))
                    hasBlankLine = true;
                ++next;
            }
            if (hasBlankLine && next < text.size())
                result += QStringLiteral("\n&#32;\n");
            continue;
        }

        const int newline = text.indexOf(QLatin1Char('\n'), position);
        if (newline == -1) {
            result += text.mid(position);
            break;
        }

        const QString currentLine = text.mid(position, newline - position);
        result += currentLine;

        const int nextLineEnd = text.indexOf(QLatin1Char('\n'), newline + 1);
        const QString nextLine = text.mid(
            newline + 1,
            nextLineEnd == -1 ? text.size() - newline - 1
                              : nextLineEnd - newline - 1);

        // CommonMark treats consecutive prose lines, including lines in
        // the same blockquote, as soft whitespace. Keep structural breaks.
        const bool blankBoundary = nextLine.trimmed().isEmpty();
        const bool blankLine = currentLine.trimmed().isEmpty();
        const bool beforeFence = newline + 1 < text.size()
            && fencedBlockEnd(text, newline + 1) != -1;
        const bool tableStarts = containsUnescapedPipe(currentLine)
            && isTableDelimiter(nextLine);
        if (tableStarts) {
            inTable = true;
        }
        const bool tableBoundary = inTable
            && (containsUnescapedPipe(currentLine)
                || isTableDelimiter(currentLine));

        QString currentQuoteContent;
        QString nextQuoteContent;
        const int currentQuoteDepth = quoteDepth(currentLine, currentQuoteContent);
        const int nextQuoteDepth = quoteDepth(nextLine, nextQuoteContent);
        const bool quotedProseContinuation = currentQuoteDepth > 0
            && currentQuoteDepth == nextQuoteDepth
            && !currentQuoteContent.isEmpty()
            && !nextQuoteContent.isEmpty()
            && !startsMarkdownBlock(currentQuoteContent)
            && !startsMarkdownBlock(nextQuoteContent)
            && !containsUnescapedPipe(currentQuoteContent)
            && !containsUnescapedPipe(nextQuoteContent);

        const bool structuralBoundary =
            (startsMarkdownBlock(nextLine) && !quotedProseContinuation)
            || tableStarts || tableBoundary;

        // Markdown collapses a run of blank lines into one paragraph
        // boundary. Our compact layout clears the paragraph margins, so
        // retain one extra line break on the prose side of that boundary.
        // Keep the original blank lines for Markdown block recognition.
        // A reference definition is metadata. Appending U+2028 there can
        // make the separator part of the link destination.
        static const QRegularExpression referenceDefinition(
            QStringLiteral(R"(^ {0,3}\[.+\]:)"));
        if (blankBoundary && !blankLine && !tableBoundary
            && !startsMarkdownBlock(currentLine)
            && !referenceDefinition.match(currentLine).hasMatch()) {
            int next = newline + 1;
            while (next < text.size() && text.at(next).isSpace())
                ++next;
            if (next < text.size()) {
                while (result.endsWith(QLatin1Char(' ')) || result.endsWith(QLatin1Char('\t')))
                    result.chop(1);
                // MD4C can treat U+2028 as a word character. After punctuation
                // that prevents a final emphasis run from closing. An empty
                // inline link supplies a punctuation boundary with no visible
                // text or trailing space in the rendered paragraph.
                if (result.endsWith(QLatin1Char('*')) || result.endsWith(QLatin1Char('_')))
                    result += QStringLiteral("[]()");
                result += QChar(QChar::LineSeparator);
            }
        }

        if (!blankLine && !blankBoundary && !beforeFence && !structuralBoundary
            && newline + 1 < text.size()) {
            int trailingSpaces = 0;
            for (int i = result.size() - 1;
                 i >= 0 && result.at(i) == QLatin1Char(' '); --i) {
                ++trailingSpaces;
            }
            while (trailingSpaces++ < 2) {
                result += QLatin1Char(' ');
            }
        }

        if (inTable && !nextLine.isEmpty()
            && !containsUnescapedPipe(nextLine)
            && !isTableDelimiter(nextLine)) {
            inTable = false;
        }

        result += QLatin1Char('\n');
        position = newline + 1;
    }
    return result;
}

QString promoteMultilineCodeSpans(const QString& text)
{
    QString result;
    result.reserve(text.size());

    int position = 0;
    while (position < text.size()) {
        if (position == 0 || text.at(position - 1) == QLatin1Char('\n')) {
            const int fenceEnd = fencedBlockEnd(text, position);
            if (fenceEnd != -1) {
                result += text.mid(position, fenceEnd - position);
                position = fenceEnd;
                continue;
            }
        }

        if (text.at(position) != QLatin1Char('`') || isEscaped(text, position)) {
            result += text.at(position);
            ++position;
            continue;
        }

        const int delimiterLength = backtickRunLength(text, position);
        if (delimiterLength > 2) {
            result += text.mid(position, delimiterLength);
            position += delimiterLength;
            continue;
        }

        int closingPosition = position + delimiterLength;
        while (closingPosition < text.size()) {
            if (text.at(closingPosition) != QLatin1Char('`')) {
                ++closingPosition;
                continue;
            }

            const int closingLength = backtickRunLength(text, closingPosition);
            if (closingLength == delimiterLength && !isEscaped(text, closingPosition)) {
                break;
            }
            closingPosition += closingLength;
        }

        if (closingPosition >= text.size()) {
            result += text.mid(position, delimiterLength);
            position += delimiterLength;
            continue;
        }

        const int contentStart = position + delimiterLength;
        const QString content = text.mid(contentStart, closingPosition - contentStart);
        if (!content.contains(QLatin1Char('\n'))) {
            result += text.mid(position, closingPosition + delimiterLength - position);
            position = closingPosition + delimiterLength;
            continue;
        }

        // CommonMark intentionally collapses whitespace inside multiline code
        // spans. Mattermost messages in the wild also contain multiline snippets
        // wrapped in one or two backticks, so promote those spans to a fenced
        // code block before handing the text to QTextDocument's Markdown parser.
        const int fenceLength = std::max(3, longestBacktickRun(content) + 1);
        const QString fence(fenceLength, QLatin1Char('`'));
        const bool startsAtLineStart = position == 0 || text.at(position - 1) == QLatin1Char('\n');
        const int afterClosing = closingPosition + delimiterLength;
        const bool endsAtLineEnd = afterClosing == text.size() || text.at(afterClosing) == QLatin1Char('\n');

        if (!startsAtLineStart) {
            if (!result.endsWith(QLatin1Char('\n'))) {
                result += QLatin1Char('\n');
            }
            result += QLatin1Char('\n');
        }

        result += fence;
        result += QLatin1Char('\n');
        result += content;
        if (!content.endsWith(QLatin1Char('\n'))) {
            result += QLatin1Char('\n');
        }
        result += fence;

        if (!endsAtLineEnd) {
            result += QStringLiteral("\n\n");
        }

        position = afterClosing;
    }

    return result;
}

void forceInlineCodeFont(QTextDocument& document, const QColor& background)
{
    // Qt's Markdown parser marks code spans as fixed-pitch, but on Qt 5 it
    // can retain the generic "monospace" family without resolving the actual
    // installed typewriter font. Resolve it while preserving the span's size
    // and foreground; apply only a subtle, palette-derived background.
    const QFont fixedFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QTextCharFormat codeFormat;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    codeFormat.setFontFamilies(QStringList {fixedFont.family()});
#else
    codeFormat.setFontFamily(fixedFont.family());
#endif
    codeFormat.setFontFixedPitch(true);
    codeFormat.setBackground(background);

    QVector<QPair<int, int>> spans;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat blockFormat = block.blockFormat();
        if (blockFormat.nonBreakableLines()
            || blockFormat.hasProperty(QTextFormat::BlockCodeFence)
            || blockFormat.hasProperty(QTextFormat::BlockCodeLanguage)) {
            continue; // Fenced code has its own editor and background.
        }
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) {
                continue;
            }
            const QTextCharFormat format = fragment.charFormat();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QString family = format.fontFamilies().toStringList().join(QLatin1Char(' '));
#else
            const QString family = format.fontFamily();
#endif
            if (format.fontFixedPitch()
                || family.contains(QStringLiteral("mono"), Qt::CaseInsensitive)
                || family.contains(QStringLiteral("courier"), Qt::CaseInsensitive)) {
                spans.push_back(qMakePair(fragment.position(), fragment.length()));
            }
        }
    }

    for (const auto& span : spans) {
        QTextCursor cursor(&document);
        cursor.setPosition(span.first);
        cursor.setPosition(span.first + span.second, QTextCursor::KeepAnchor);
        cursor.mergeCharFormat(codeFormat);
    }
}


#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
void restoreQt5InlineCodeFont(QTextDocument& document, const QString& markdown,
                              const QColor& background)
{
    // Qt 5.15's Markdown parser removes inline backticks but loses the code
    // character format on some builds. Restore it from Markdown's delimiters,
    // never interpreting HTML and never modifying the rendered text itself.
    const QString plain = document.toPlainText();
    const QFont fixedFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QTextCharFormat codeFont;
    codeFont.setFontFamily(fixedFont.family());
    codeFont.setFontFixedPitch(true);
    codeFont.setBackground(background);

    // Use a second parse with unique placeholders inside code spans to
    // recover their actual positions. Searching for the code text itself
    // can accidentally style identical prose that precedes the span.
    QString prefix = QStringLiteral("MLInlineCodeMarker");
    while (markdown.contains(prefix) || plain.contains(prefix))
        prefix += QLatin1Char('X');
    struct Span {
        int start;
        int length;
        QString content;
        QString marker;
    };
    QVector<Span> spans;
    for (int i = 0; i < markdown.size();) {
        if (i == 0 || markdown.at(i - 1) == QLatin1Char('\n')) {
            const int fenceEnd = fencedBlockEnd(markdown, i);
            if (fenceEnd != -1) {
                i = fenceEnd;
                continue;
            }
        }
        if (markdown.at(i) == QLatin1Char('\\')
            && i + 1 < markdown.size()) {
            i += 2;
            continue;
        }
        if (markdown.at(i) != QLatin1Char('`')) {
            ++i;
            continue;
        }
        const int opening = i;
        while (i < markdown.size() && markdown.at(i) == QLatin1Char('`')) {
            ++i;
        }
        const int tickCount = i - opening;
        // Fenced blocks are handled by CodeBlockEdit; do not mistake a fence
        // or a multiline block's delimiters for inline code.
        if (tickCount >= 3) {
            continue;
        }

        int closing = -1;
        for (int j = i; j < markdown.size();) {
            if (markdown.at(j) == QLatin1Char('\\')
                && j + 1 < markdown.size()) {
                j += 2;
                continue;
            }
            if (markdown.at(j) != QLatin1Char('`')) {
                ++j;
                continue;
            }
            const int runStart = j;
            while (j < markdown.size() && markdown.at(j) == QLatin1Char('`')) {
                ++j;
            }
            if (j - runStart == tickCount) {
                closing = runStart;
                break;
            }
        }
        if (closing < 0) {
            continue;
        }

        QString content = markdown.mid(i, closing - i);
        content.replace(QLatin1Char('\n'), QLatin1Char(' '));
        // CommonMark collapses a single boundary space when both ends are
        // padded (unless the entire code span consists of spaces).
        if (content.size() >= 2
            && content.front() == QLatin1Char(' ')
            && content.back() == QLatin1Char(' ')
            && !content.trimmed().isEmpty()) {
            content = content.mid(1, content.size() - 2);
        }
        if (!content.isEmpty())
            spans.push_back({i, closing - i, content,
                             prefix + QString::number(spans.size()) + QLatin1Char('Z')});
        i = closing + tickCount;
    }
    if (spans.isEmpty())
        return;
    QString marked = markdown;
    for (auto it = spans.crbegin(); it != spans.crend(); ++it)
        marked.replace(it->start, it->length, it->marker);
    QTextDocument probe;
    QTextDocument::MarkdownFeatures features(QTextDocument::MarkdownDialectGitHub);
    features.setFlag(QTextDocument::MarkdownNoHTML);
    probe.setMarkdown(preserveUserLineBreaks(marked), features);
    QString reconstructed = probe.toPlainText();
    QVector<QPair<int, int>> ranges;
    int searchFrom = 0;
    for (const auto& span : spans) {
        const int start = reconstructed.indexOf(span.marker, searchFrom);
        if (start < 0)
            return;
        reconstructed.replace(start, span.marker.size(), span.content);
        ranges.push_back({start, span.content.size()});
        searchFrom = start + span.content.size();
    }
    // A malformed or ambiguous Markdown span must not format unrelated text.
    if (reconstructed != plain)
        return;
    for (const auto& range : ranges) {
        QTextCursor cursor(&document);
        cursor.setPosition(range.first);
        cursor.setPosition(range.first + range.second, QTextCursor::KeepAnchor);
        cursor.mergeCharFormat(codeFont);
    }
}
#endif

bool rangeAlreadyFormattedAsLinkOrCode(QTextDocument& document, int position, int length,
                                       bool allowLabel = false)
{
    QTextCursor cursor(&document);
    QString labelHref;
    for (int i = 0; i < length; ++i) {
        cursor.setPosition(position + i + 1);
        const QTextCharFormat format = cursor.charFormat();
        if (allowLabel && i && format.anchorHref() != labelHref)
            return true;
        if (allowLabel && format.isAnchor() && i == 0) {
            // A bare URL is its own label. Keep its literal path intact.
            labelHref = format.anchorHref();
            const int offset = position - cursor.block().position();
            const QString text = cursor.block().text();
            const int start = text.lastIndexOf(labelHref, offset);
            if (start >= 0 && start + labelHref.size() >= offset + length)
                return true;
        }
        if (format.fontFixedPitch() || (format.isAnchor() && !allowLabel)) {
            return true;
        }
    }
    return false;
}

void linkifyBareUrls(QTextDocument& document, const QString& markdown)
{
    // Qt/MD4C versions differ in recognizing long percent-encoded bare URLs:
    // they may leave plain text or already create an incomplete anchor.
    // Only on an ambiguous existing anchor, parse the same input once without
    // permissive autolinks to distinguish a bare URL from an explicit link.
    // Never rewrite explicit Markdown/angle links or code.
    std::unique_ptr<QTextDocument> explicitLinks;
    bool sameText = false;
    const auto isBare = [&](int position, int length) {
        if (!explicitLinks) {
            explicitLinks = std::make_unique<QTextDocument>();
            explicitLinks->setDefaultFont(document.defaultFont());
            QTextDocument::MarkdownFeatures features(QTextDocument::MarkdownDialectGitHub);
            features.setFlag(QTextDocument::MarkdownNoHTML);
            // Qt passes these MD4C feature bits through its MarkdownFeatures
            // API: permissive URL (0x4), email (0x8), WWW (0x400).
            // CommonMark links, including <https://...>, remain enabled.
            constexpr auto permissive = static_cast<QTextDocument::MarkdownFeature>(0x040c);
            features.setFlag(permissive, false);
            explicitLinks->setMarkdown(markdown, features);
            sameText = explicitLinks->toRawText() == document.toRawText();
        }
        return sameText && !rangeAlreadyFormattedAsLinkOrCode(*explicitLinks, position, length);
    };
    // QTextBlock retains hard breaks as U+2028. Let \s stop at Unicode
    // whitespace without decoding any percent escapes in the URL.
    static const QRegularExpression urlExpression(
        QStringLiteral(R"(https?://[^\s<>"'`]+)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);

    QList<LinkReplacement> replacements;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QString blockText = block.text();
        QRegularExpressionMatchIterator matches = urlExpression.globalMatch(blockText);
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            QString href = match.captured(0);

            // Sentence punctuation immediately after a URL is not part of the
            // address. Dots inside a path or host remain intact. For a bare
            // URL a trailing period is prose; explicit Markdown links can
            // still specify a URL that actually ends in a dot.
            const auto openParens = href.count(QLatin1Char('('));
            auto closeParens = href.count(QLatin1Char(')'));
            const auto openBrackets = href.count(QLatin1Char('['));
            auto closeBrackets = href.count(QLatin1Char(']'));
            while (!href.isEmpty()) {
                const QChar tail = href.back();
                if (tail == QLatin1Char('.') || tail == QLatin1Char(',')
                    || tail == QLatin1Char(';') || tail == QLatin1Char('!')
                    || tail == QLatin1Char('?')) {
                    href.chop(1);
                } else if (tail == QLatin1Char(')') && closeParens > openParens) {
                    --closeParens;
                    href.chop(1);
                } else if (tail == QLatin1Char(']') && closeBrackets > openBrackets) {
                    --closeBrackets;
                    href.chop(1);
                } else {
                    break;
                }
            }
            if (href.isEmpty()) {
                continue;
            }

            const int position = block.position() + static_cast<int>(match.capturedStart(0));
            const int length = href.size();
            int trailingLength = 0;
            if (rangeAlreadyFormattedAsLinkOrCode(document, position, length)) {
                // Some native autolinks include the break in their target or
                // clickable range. Check that character alongside punctuation.
                const int end = int(match.capturedEnd());
                const bool beforeBreak = end < blockText.size()
                    && blockText.at(end) == QChar::LineSeparator;
                if ((!beforeBreak && !href.contains(QLatin1Char('%')))
                    || !QUrl(href, QUrl::StrictMode).isValid())
                    continue;
                QTextCursor cursor(&document);
                const int matchedLength = int(match.capturedLength()) + (beforeBreak ? 1 : 0);
                bool hasAnchor = false;
                bool correct = true;
                bool code = false;
                for (int i = 0; i < matchedLength; ++i) {
                    cursor.setPosition(position + i + 1);
                    const auto format = cursor.charFormat();
                    code |= format.fontFixedPitch();
                    hasAnchor |= format.isAnchor();
                    correct &= i < length
                        ? format.isAnchor() && format.anchorHref() == href
                        : !format.isAnchor();
                }
                if (code || !hasAnchor || correct || !isBare(position, matchedLength))
                    continue;
                trailingLength = matchedLength - length;
            }

            replacements.push_back(LinkReplacement {position, length, href, trailingLength});
        }
    }

    // Formatting does not change positions, nevertheless apply from the end so
    // this remains safe if the implementation later needs textual cleanup.
    std::sort(replacements.begin(), replacements.end(),
              [](const LinkReplacement& left, const LinkReplacement& right) {
        return left.position > right.position;
    });

    for (const LinkReplacement& replacement : replacements) {
        QTextCursor cursor(&document);
        cursor.setPosition(replacement.position);
        cursor.setPosition(replacement.position + replacement.length, QTextCursor::KeepAnchor);
        QTextCharFormat format;
        format.setAnchor(true);
        format.setAnchorHref(replacement.href);
        format.setFontUnderline(false);
        cursor.mergeCharFormat(format);
        // If the native autolink swallowed sentence punctuation, recover its
        // unlinked formatting from the same-position explicit-only parse.
        for (int i = 0; i < replacement.trailingLength; ++i) {
            const int position = replacement.position + replacement.length + i;
            cursor.setPosition(position + 1);
            if (!cursor.charFormat().isAnchor())
                continue;
            QTextCursor source(explicitLinks.get());
            source.setPosition(position + 1);
            cursor.setPosition(position, QTextCursor::KeepAnchor);
            cursor.setCharFormat(source.charFormat());
        }
    }
}

void linkifyHashtags(QTextDocument& document)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const auto blockFormat = block.blockFormat();
        if (blockFormat.nonBreakableLines()
            || blockFormat.hasProperty(QTextFormat::BlockCodeFence)
            || blockFormat.hasProperty(QTextFormat::BlockCodeLanguage))
            continue;
        const QString text = block.text();
        auto matches = HashtagLink::expression().globalMatch(text);
        while (matches.hasNext()) {
            const auto match = matches.next();
            const int position = block.position() + int(match.capturedStart());
            const int length = int(match.capturedLength());
            if (rangeAlreadyFormattedAsLinkOrCode(document, position, length))
                continue;
            QTextCursor cursor(&document);
            cursor.setPosition(position);
            cursor.setPosition(position + length, QTextCursor::KeepAnchor);
            QTextCharFormat format;
            format.setAnchor(true);
            format.setAnchorHref(HashtagLink::href(match.captured()));
            format.setForeground(QGuiApplication::palette().color(QPalette::Link));
            cursor.mergeCharFormat(format);
        }
    }
}

bool customEmojiImageFormat(const Emoji& emoji, QTextImageFormat& imageFormat)
{
    if (!emoji.unicodeString.contains(QStringLiteral("<img"))) {
        return false;
    }

    static const QRegularExpression imageExpression(
        QStringLiteral(R"(<img\s+src=["']([^"']+)["']\s+width=(\d+)\s+height=(\d+)\s*/?>)"),
        QRegularExpression::CaseInsensitiveOption);

    const QRegularExpressionMatch match = imageExpression.match(emoji.unicodeString);
    if (!match.hasMatch()) {
        return false;
    }

    imageFormat.setName(match.captured(1));
    imageFormat.setWidth(match.captured(2).toInt());
    imageFormat.setHeight(match.captured(3).toInt());
    return true;
}

void replaceEmojisInDocument(QTextDocument& document, EmojiRegistry* registry,
                             const QString& source)
{
    QList<EmojiReplacement> replacements;
    const bool renderClassic = MLOptions::instance()->optionObject<bool>(
        EMOJI_RENDER_CLASSIC, EMOJI_RENDER_CLASSIC_DEFAULT)->value().toBool();
    // Markdown consumes backslash escapes; avoid interpreting escaped
    // emoticons until the raw-to-rendered position mapping is available.
    const bool allowClassic = renderClassic && !source.contains(QLatin1Char('\\'));

    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const auto format = block.blockFormat();
        if (format.nonBreakableLines() || format.hasProperty(QTextFormat::BlockCodeFence)
            || format.hasProperty(QTextFormat::BlockCodeLanguage))
            continue;
        const QString blockText = block.text();
        const int firstReplacement = int(replacements.size());
        QRegularExpressionMatchIterator matches = namedEmojiExpression().globalMatch(blockText);
        while (matches.hasNext()) {
            const QRegularExpressionMatch match = matches.next();
            if (rangeAlreadyFormattedAsLinkOrCode(document, block.position() + int(match.capturedStart()),
                                                  int(match.capturedLength()), true))
                continue;
            const auto emoji = registry
                ? registry->resolveByName(match.captured(1))
                : EmojiInfo::resolveBuiltInByName(match.captured(1));
            if (!emoji) {
                continue;
            }

            replacements.push_back(EmojiReplacement {
                block.position() + static_cast<int>(match.capturedStart(0)),
                static_cast<int>(match.capturedLength(0)),
                *emoji,
                match.captured(0),
            });
        }
        if (!allowClassic)
            continue;
        const int namedEnd = int(replacements.size());
        for (const auto& match : ClassicSmiley::matches(blockText)) {
            const int position = block.position() + match.start;
            if (rangeAlreadyFormattedAsLinkOrCode(document, position, match.length))
                continue;
            bool overlaps = false;
            for (int i = firstReplacement; i < namedEnd; ++i) {
                const auto& replacement = replacements.at(i);
                if (replacement.position < position + match.length
                    && position < replacement.position + replacement.length) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps)
                continue;
            const auto emoji = EmojiInfo::resolveBuiltInByName(match.name);
            if (emoji)
                replacements.push_back({position, match.length, *emoji,
                    blockText.mid(match.start, match.length)});
        }
    }

    std::sort(replacements.begin(), replacements.end(), [](const EmojiReplacement& left, const EmojiReplacement& right) {
        return left.position > right.position;
    });

    for (const EmojiReplacement& replacement: replacements) {
        QTextCursor cursor(&document);
        cursor.setPosition(replacement.position);
        cursor.setPosition(replacement.position + replacement.length, QTextCursor::KeepAnchor);
        QTextCharFormat textFormat = cursor.charFormat();
        textFormat.setToolTip(replacement.shortcode);

        QTextImageFormat imageFormat;
        if (customEmojiImageFormat(replacement.emoji, imageFormat)) {
            imageFormat.setAnchor(textFormat.isAnchor());
            imageFormat.setAnchorHref(textFormat.anchorHref());
            imageFormat.setToolTip(replacement.shortcode);
            imageFormat.setProperty(RegistryEmojiSourceProperty,
                EmojiRegistry::presentationImagePath(replacement.emoji));
            cursor.removeSelectedText();
            cursor.insertImage(imageFormat);
        } else {
            cursor.insertText(replacement.emoji.unicodeString, textFormat);
        }
    }
}

// Literal Unicode emoji have no wire shortcode to preserve. Resolve their
// exact grapheme once while formatting, not on every mouse-move event.
void applyUnicodeEmojiToolTips(QTextDocument& document)
{
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QString text = block.text();
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
        finder.toStart();
        int start = 0;
        for (int end = finder.toNextBoundary(); end >= 0; end = finder.toNextBoundary()) {
            const QString name = EmojiInfo::builtInNameForUnicode(text.mid(start, end - start));
            if (!name.isEmpty()) {
                QTextCursor cursor(&document);
                cursor.setPosition(block.position() + end);
                if (cursor.charFormat().toolTip().isEmpty()) {
                    cursor.setPosition(block.position() + start, QTextCursor::KeepAnchor);
                    QTextCharFormat tooltip;
                    tooltip.setToolTip(QStringLiteral(":%1:").arg(name));
                    cursor.mergeCharFormat(tooltip);
                }
            }
            start = end;
        }
    }
}

bool hasNonImageText(const QString& text)
{
    for (const QChar character: text) {
        if (!character.isSpace() && character != QChar::ObjectReplacementCharacter) {
            return true;
        }
    }
    return false;
}

bool shouldRenderImageAsBlock(const QTextImageFormat& imageFormat)
{
    constexpr qreal maxInlineImageSize = 64.0;

    const qreal width = imageFormat.width();
    const qreal height = imageFormat.height();
    if (width > maxInlineImageSize || height > maxInlineImageSize) {
        return true;
    }

    // Markdown images generally have no explicit dimensions. They are content
    // images, not emoji, and must not share a QTextLine with message text.
    return width <= 0.0 && height <= 0.0;
}

void clearBlockMargins(const QTextBlock& block)
{
    if (!block.isValid()) {
        return;
    }

    QTextCursor cursor(block);
    QTextBlockFormat format = block.blockFormat();
    format.setTopMargin(0);
    format.setBottomMargin(0);
    cursor.setBlockFormat(format);
}

void separateLargeImages(QTextDocument& document)
{
    // Split one mixed text/image block at a time and restart after each edit,
    // because QTextFragment positions are invalidated by insertBlock().
    for (;;) {
        bool changed = false;

        for (QTextBlock block = document.begin(); block.isValid() && !changed; block = block.next()) {
            const QString blockText = block.text();

            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid() || !fragment.charFormat().isImageFormat()) {
                    continue;
                }

                const QTextImageFormat imageFormat = fragment.charFormat().toImageFormat();
                if (!shouldRenderImageAsBlock(imageFormat)) {
                    continue;
                }

                const int offset = fragment.position() - block.position();
                const bool hasTextBefore = hasNonImageText(blockText.left(offset));
                const bool hasTextAfter = hasNonImageText(blockText.mid(offset + fragment.length()));

                if (!hasTextBefore && !hasTextAfter) {
                    clearBlockMargins(block);
                    continue;
                }

                if (hasTextAfter) {
                    QTextCursor cursor(&document);
                    cursor.setPosition(fragment.position() + fragment.length());
                    cursor.insertBlock();
                }

                if (hasTextBefore) {
                    QTextCursor cursor(&document);
                    cursor.setPosition(fragment.position());
                    cursor.insertBlock();
                }

                changed = true;
                break;
            }
        }

        if (!changed) {
            break;
        }
    }

    // Keep compact prose and image paragraphs; actual list items need a
    // little vertical separation and a native hanging indent.
    const qreal listGap = std::max<qreal>(3.0, QFontMetricsF(document.defaultFont()).height() * 0.30);
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        if (block.textList()) {
            QTextCursor cursor(block);
            auto format = block.blockFormat();
            format.setTopMargin(listGap);
            format.setBottomMargin(listGap);
            cursor.setBlockFormat(format);
        } else {
            clearBlockMargins(block);
        }
    }
}

// QTextBrowser displays character-format tooltips natively. Apply them after
// Markdown parsing and bare-URL detection so every hyperlink works alike.
void applyLinkToolTips(QTextDocument& document)
{
    QList<LinkReplacement> links;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid())
                continue;
            const QTextCharFormat format = fragment.charFormat();
            const QString href = format.anchorHref();
            if (format.isAnchor() && !href.isEmpty())
                links.push_back({fragment.position(), fragment.length(), href});
        }
    }

    // Reformat from the end so no live fragment iterators are invalidated.
    for (auto it = links.crbegin(); it != links.crend(); ++it) {
        QTextCursor cursor(&document);
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        QTextCharFormat tooltipFormat;
        tooltipFormat.setToolTip(it->href);
        tooltipFormat.setFontUnderline(false);
        // Qt-created links and our fallback anchors must use the same
        // palette role. An anchor alone does not guarantee visual styling.
        const QUrl url(it->href);
        if (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http")) {
            tooltipFormat.setForeground(QGuiApplication::palette().color(QPalette::Link));
        }
        cursor.mergeCharFormat(tooltipFormat);
    }
}

// QTextDocument's HTML exporter drops QTextFormat::TextToolTip, while Qt's
// HTML importer reads title attributes. Restore titles on exported anchors
// for QLabel and other HTML-based rich-text consumers. The href has already
// been escaped by Qt's exporter and is safe to reuse as an attribute value.
QString htmlWithLinkToolTipsImpl(const QString& html)
{
    static const QRegularExpression links(
        QStringLiteral(R"LINK(<a href="([^"]+)">)LINK"));
    QRegularExpressionMatchIterator matches = links.globalMatch(html);
    if (!matches.hasNext())
        return html;

    QString result;
    result.reserve(html.size());
    qsizetype copied = 0;
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        const qsizetype end = match.capturedEnd();
        result += html.mid(copied, end - copied - 1);
        result += QStringLiteral(" title=\"") + match.captured(1)
            + QStringLiteral("\">");
        copied = end;
    }
    result += html.mid(copied);
    return result;
}

} // namespace

void buildMarkdownDocument(QTextDocument& document, const QString& text,
                           EmojiRegistry* registry, const QColor& inlineCodeTextColor)
{
    // QTextDocument::clear() is allowed to reset document-level state. Preserve
    // the caller's base font explicitly because Markdown heading sizes are
    // relative to it and chat typography can change at runtime.
    const QFont baseFont = document.defaultFont();
    document.clear();
    document.setDefaultFont(baseFont);
    document.setDocumentMargin(0);

    // Preserve Markdown escapes and entities. In particular, do not HTML-escape
    // quotes or ampersands before parsing: entities inside code spans are not
    // decoded by CommonMark, which used to turn a literal `"` into &quot;.
    // Raw HTML is disabled at the parser level instead.
    QTextDocument::MarkdownFeatures features(QTextDocument::MarkdownDialectGitHub);
    features.setFlag(QTextDocument::MarkdownNoHTML);
    QString normalized = text;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QString markdown = promoteMultilineCodeSpans(normalizeQuotedListMarkers(normalized));
    const QString preparedMarkdown = preserveUserLineBreaks(markdown);
    document.setMarkdown(preparedMarkdown, features);
    // Use a translucent text-color overlay so the tint follows both dark and
    // light themes, including differently colored chat bubbles and quotes.
    QColor inlineBackground = inlineCodeTextColor.isValid()
        ? inlineCodeTextColor : QGuiApplication::palette().color(QPalette::Text);
    inlineBackground.setAlpha(22);
    forceInlineCodeFont(document, inlineBackground);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    restoreQt5InlineCodeFont(document, markdown, inlineBackground);
#endif

    // Complete or repair bare HTTP(S) links after Markdown parsing.
    linkifyBareUrls(document, preparedMarkdown);
    linkifyHashtags(document);

    // Emoji are applied after Markdown parsing. Custom emoji are inserted as
    // QTextImageFormat objects, so enabling raw user HTML is unnecessary.
    replaceEmojisInDocument(document, registry, text);
    applyUnicodeEmojiToolTips(document);
    separateLargeImages(document);
    applyLinkToolTips(document);
}
#endif

QString htmlWithLinkToolTips(const QString& html)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    return htmlWithLinkToolTipsImpl(html);
#else
    return html;
#endif
}

QString formatMessageText(const QString& text, EmojiRegistry* registry)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    QTextDocument document;
    buildMarkdownDocument(document, text, registry);
    return htmlWithLinkToolTips(document.toHtml());
#else
    QString result(text.toHtmlEscaped());
    result.replace("\n", "<br>");

    int linkStart = 0;
    int linkEnd = 0;

    replaceEmojis(result, registry);

    do {
        QLatin1String lookups[2] = { QLatin1String("http://"), QLatin1String("https://") };
        QLatin1String* useLookup = nullptr;

        for (auto& lookup: lookups) {
            linkStart = result.indexOf(lookup, linkEnd);
            if (linkStart != -1) {
                useLookup = &lookup;
                break;
            }
        }

        if (!useLookup) {
            break;
        }

        for (linkEnd = linkStart + useLookup->size(); linkEnd < result.size(); ++linkEnd) {
            if (result.at(linkEnd) == ' ' || result.at(linkEnd) == '<') {
                break;
            }
        }

        const int size = linkEnd - linkStart;
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        result.insert(linkEnd, "\">" + QStringRef(&result, linkStart, size) + "</a>");
#else
        const QStringView stringView(result);
        result.insert(linkEnd, "\">" + stringView.sliced(linkStart, size).toString() + "</a>");
#endif
        result.insert(linkStart, "<a href=\"");

        linkEnd += size + 15;
    } while (linkStart != -1);

    return result;
#endif
}

} // namespace MessageFormatter
} // namespace Mattermost