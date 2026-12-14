#include "QuotedReplyFormat.h"

#include <algorithm>
#include <QStringList>
#include <QRegularExpression>

namespace Mattermost::QuotedReplyFormat {
namespace {

QString escapeLinkLabel(QString text)
{
    text.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    text.replace(QLatin1Char('['), QStringLiteral("\\["));
    text.replace(QLatin1Char(']'), QStringLiteral("\\]"));
    return text;
}

int markdownFenceRun(const QString& line, QChar& fenceCharacter, int& contentStart)
{
    int position = 0;
    while (position < line.size() && position < 3 && line.at(position) == QLatin1Char(' ')) {
        ++position;
    }
    contentStart = position;
    if (position >= line.size()) {
        return 0;
    }

    const QChar character = line.at(position);
    if (character != QLatin1Char('`') && character != QLatin1Char('~')) {
        return 0;
    }

    int run = 0;
    while (position + run < line.size() && line.at(position + run) == character) {
        ++run;
    }
    if (run < 3) {
        return 0;
    }
    fenceCharacter = character;
    contentStart = position + run;
    return run;
}

bool extractQuoteLine(const QString& line, QString& content)
{
    int position = 0;
    while (position < line.size() && position < 3 && line.at(position) == QLatin1Char(' ')) {
        ++position;
    }
    if (position >= line.size() || line.at(position) != QLatin1Char('>')) {
        return false;
    }

    ++position;
    if (position < line.size() && line.at(position) == QLatin1Char(' ')) {
        ++position;
    }
    content = line.mid(position);
    return true;
}

} // namespace

QVector<MessageSegment> splitMessageSegments(const QString& message, bool separateFences)
{
    QVector<MessageSegment> result;
    const QStringList lines = message.split(QLatin1Char('\n'), Qt::KeepEmptyParts);

    bool inFence = false;
    QChar fenceCharacter;
    int fenceLength = 0;

    auto append = [&result, separateFences](bool quote, const QString& line, bool fenced = false) {
        fenced = separateFences && fenced;
        if (result.isEmpty() || result.back().quote != quote || result.back().fenced != fenced) {
            result.push_back(MessageSegment {quote, line, fenced});
        } else {
            result.back().text += QLatin1Char('\n');
            result.back().text += line;
        }
    };

    for (const QString& line : lines) {
        QString renderedLine = line;

        QChar candidateCharacter;
        int afterFence = 0;
        const int candidateLength = markdownFenceRun(line, candidateCharacter, afterFence);

        if (inFence) {
            append(false, renderedLine, true);
            if (candidateLength >= fenceLength && candidateCharacter == fenceCharacter
                && line.mid(afterFence).trimmed().isEmpty()) {
                inFence = false;
                fenceCharacter = QChar();
                fenceLength = 0;
            }
            continue;
        }

        if (candidateLength >= 3) {
            inFence = true;
            fenceCharacter = candidateCharacter;
            fenceLength = candidateLength;
            append(false, renderedLine, true);
            continue;
        }

        append(extractQuoteLine(line, renderedLine), renderedLine);
    }

    // A blank source line can separate paragraphs of the same Markdown
    // blockquote. Keep them in one widget so its border remains continuous.
    // Non-empty prose between quotes still starts a separate quote.
    QVector<MessageSegment> merged;
    for (const MessageSegment& segment : result) {
        if (segment.quote && merged.size() >= 2
            && merged.back().text.trimmed().isEmpty()
            && !merged.back().quote && !merged.back().fenced
            && merged.at(merged.size() - 2).quote) {
            const QString blankLines = merged.back().text;
            merged.removeLast();
            merged.back().text += QLatin1Char('\n');
            merged.back().text += blankLines;
            merged.back().text += QLatin1Char('\n');
            merged.back().text += segment.text;
        } else {
            merged.push_back(segment);
        }
    }
    return merged;
}

QString buildSelection(const QString& postId, const QString& author, const QString& selection)
{
    static const QRegularExpression safeId(QStringLiteral("^[A-Za-z0-9_-]+$"));
    if (!safeId.match(postId).hasMatch() || selection.trimmed().isEmpty())
        return {};

    QString text = selection;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    text.replace(QChar::LineSeparator, QLatin1Char('\n'));

    const QString name = author.simplified();
    QString result = QStringLiteral("> [%1](/_redirect/pl/%2)")
        .arg(escapeLinkLabel(name.isEmpty() ? QStringLiteral("deleted user") : name), postId);
    // The selected text is rendered plain text, not an arbitrary Markdown
    // fragment. Escape punctuation so it cannot open nested formatting.
    const QString punctuation = QStringLiteral("\\`*_{}[]<>#+-.!~|");
    for (const QString& line : text.split(QLatin1Char('\n'), Qt::KeepEmptyParts)) {
        result += QStringLiteral("\n> ");
        for (const QChar ch : line) {
            if (punctuation.contains(ch))
                result += QLatin1Char('\\');
            result += ch;
        }
    }
    return result;
}

SelectionInsertion insertSelection(const QString& draft, int position, const QString& quote)
{
    if (position < 0 || position > draft.size() || quote.isEmpty())
        return {};
    QString insertion;
    const QString before = draft.left(position);
    if (!before.isEmpty() && !before.endsWith(QStringLiteral("\n\n")))
        insertion = before.endsWith(QLatin1Char('\n')) ? QStringLiteral("\n") : QStringLiteral("\n\n");
    insertion += quote;
    insertion += QStringLiteral("\n\n");
    const int cursor = position + int(insertion.size());
    // Inserting mid-draft must not replace the selected or trailing text.
    if (position < draft.size())
        insertion += QStringLiteral("\n\n");
    return {insertion, cursor};
}

QString compactText(const QString& message, bool hasAttachments, int limit)
{
    QString text = message;
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text = text.simplified();

    if (text.isEmpty() && hasAttachments) {
        text = QStringLiteral("[attachment]");
    } else if (text.isEmpty()) {
        text = QStringLiteral("[empty message]");
    }

    limit = std::max(2, limit);
    if (text.size() > limit) {
        text.truncate(limit - 1);
        text += QChar(0x2026);
    }
    return text;
}

QString buildFallback(const QString& postId,
                      const QString& author,
                      const QString& message,
                      bool hasAttachments)
{
    if (postId.isEmpty()) {
        return QString();
    }

    const QString safeAuthor = escapeLinkLabel(
        author.isEmpty() ? QStringLiteral("deleted user") : author);
    const QString quote = compactText(stripFallback(message), hasAttachments);

    return QStringLiteral("> [Replying to %1](/_redirect/pl/%2)\n> %3\n>\n\n")
        .arg(safeAuthor, postId, quote);
}

QString fallbackPrefix(const QString& wireMessage)
{
    if (!wireMessage.startsWith(QStringLiteral("> [Replying to "))) {
        return QString();
    }

    static const QString terminator = QStringLiteral("\n>\n\n");
    const int end = wireMessage.indexOf(terminator);
    if (end < 0) {
        return QString();
    }
    return wireMessage.left(end + terminator.size());
}

QString stripFallback(const QString& wireMessage)
{
    const QString prefix = fallbackPrefix(wireMessage);
    return prefix.isEmpty() ? wireMessage : wireMessage.mid(prefix.size());
}

FallbackPreview parseFallback(const QString& wireMessage, const QString& expectedPostId)
{
    if (expectedPostId.isEmpty())
        return {};
    const auto prefix = fallbackPrefix(wireMessage);
    const auto headerEnd = prefix.indexOf(QLatin1Char('\n'));
    const QString opening = QStringLiteral("> [Replying to ");
    const QString suffix = QStringLiteral("](/_redirect/pl/%1)").arg(expectedPostId);
    const auto header = prefix.left(headerEnd);
    if (headerEnd < 0 || !header.startsWith(opening) || !header.endsWith(suffix)
        || header.size() < opening.size() + suffix.size())
        return {};
    const auto escaped = header.mid(opening.size(), header.size() - opening.size() - suffix.size());
    QString author;
    for (int i = 0; i < escaped.size(); ++i) {
        if (escaped.at(i) == QLatin1Char('\\') && i + 1 < escaped.size()
            && QStringLiteral("\\[]").contains(escaped.at(i + 1)))
            ++i;
        author.append(escaped.at(i));
    }
    const QString tail = QStringLiteral("\n>\n\n");
    const auto quoteLine = prefix.mid(headerEnd + 1, prefix.size() - headerEnd - 1 - tail.size());
    if (!quoteLine.startsWith(QStringLiteral("> ")) || quoteLine.contains(QLatin1Char('\n')))
        return {};
    return {author, quoteLine.mid(2), wireMessage.mid(prefix.size()), true};
}

} // namespace Mattermost::QuotedReplyFormat
