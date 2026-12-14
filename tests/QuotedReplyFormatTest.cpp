#include <QtTest>

#include "chat-area/QuotedReplyFormat.h"

using namespace Mattermost;

class QuotedReplyFormatTest final : public QObject
{
    Q_OBJECT

private slots:
    void buildsOfficialClientFallback()
    {
        const QString prefix = QuotedReplyFormat::buildFallback(
            QStringLiteral("post-id"), QStringLiteral("Alice"),
            QStringLiteral("first line\nsecond line"), false);

        QVERIFY(prefix.startsWith(
            QStringLiteral("> [Replying to Alice](/_redirect/pl/post-id)\n> ")));
        QVERIFY(prefix.contains(QStringLiteral("first line second line")));
        QVERIFY(prefix.endsWith(QStringLiteral("\n>\n\n")));
    }

    void stripsOnlyOurGeneratedFallback()
    {
        const QString prefix = QuotedReplyFormat::buildFallback(
            QStringLiteral("post-id"), QStringLiteral("Alice"),
            QStringLiteral("quoted"), false);
        const QString body = QStringLiteral("my answer");

        QCOMPARE(QuotedReplyFormat::stripFallback(prefix + body), body);
        QCOMPARE(QuotedReplyFormat::fallbackPrefix(prefix + body), prefix);

        const QString userBlockquote = QStringLiteral("> ordinary quote\n\nanswer");
        QCOMPARE(QuotedReplyFormat::stripFallback(userBlockquote), userBlockquote);
    }

    void fallbackRequiresMatchingReplyIdentity()
    {
        const auto message = QuotedReplyFormat::buildFallback(QStringLiteral("post-id"),
            QStringLiteral("A [B] \\ C"), QStringLiteral("quoted body"), false) + QStringLiteral("answer");
        const auto preview = QuotedReplyFormat::parseFallback(message, QStringLiteral("post-id"));
        QVERIFY(preview.valid);
        QCOMPARE(preview.author, QStringLiteral("A [B] \\ C"));
        QCOMPARE(preview.text, QStringLiteral("quoted body"));
        QCOMPARE(preview.body, QStringLiteral("answer"));
        QVERIFY(!QuotedReplyFormat::parseFallback(message, QStringLiteral("different")).valid);
    }

    void partialSelectionPreservesLinesAndDraft()
    {
        const auto quote = QuotedReplyFormat::buildSelection(
            QStringLiteral("post-id"), QStringLiteral("User [A]"),
            QStringLiteral("first *line*\u2029> second\n\nlast"));
        QCOMPARE(quote, QStringLiteral("> [User \\[A\\]](/_redirect/pl/post-id)\n"
            "> first \\*line\\*\n> \\> second\n> \n> last"));
        QVERIFY(QuotedReplyFormat::buildSelection(QStringLiteral("post-id"), {}, QStringLiteral(" \n")).isEmpty());
        QVERIFY(QuotedReplyFormat::buildSelection(QStringLiteral("bad)id"), {}, QStringLiteral("text")).isEmpty());
        const auto first = QuotedReplyFormat::insertSelection(QStringLiteral("before"), 6, quote);
        QCOMPARE(first.text, QStringLiteral("\n\n") + quote + QStringLiteral("\n\n"));
        QCOMPARE(first.cursor, 6 + int(first.text.size()));
        const QString draft = QStringLiteral("before") + first.text + QStringLiteral("answer");
        const auto second = QuotedReplyFormat::insertSelection(draft, int(draft.size()), quote);
        QCOMPARE(second.text, first.text);
        const auto middle = QuotedReplyFormat::insertSelection(QStringLiteral("beforeafter"), 6, quote);
        QCOMPARE(middle.text.left(middle.cursor - 6), first.text);
        QCOMPARE(middle.text.mid(middle.cursor - 6), QStringLiteral("\n\n"));
        QVERIFY(QuotedReplyFormat::fallbackPrefix(quote).isEmpty());
    }

    void compactsLongQuotedText()
    {
        const QString longText(400, QLatin1Char('x'));
        const QString compact = QuotedReplyFormat::compactText(longText, false, 40);
        QCOMPARE(compact.size(), 40);
        QVERIFY(compact.endsWith(QChar(0x2026)));
    }
};

QTEST_MAIN(QuotedReplyFormatTest)
#include "QuotedReplyFormatTest.moc"
