#include <QtTest/QtTest>

#include <QPalette>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>

#include "chat-area/post/UserMentionLinkifier.h"

using namespace Mattermost;

class UserMentionLinkifierTest final : public QObject
{
    Q_OBJECT

private slots:
    void channelReferenceLinksToTeamRoute();
    void channelReferenceWithoutTeamRemainsPlain();
    void channelReferenceInCodeRemainsPlain();
    void dottedUsernamesLinkImmediatelyWithoutTrailingPunctuation();
    void mentionFollowingExistingLinkIsNotSuppressed();
    void groupAndSpecialMentionsUseSuppliedPalette();
    void fencedCodeAndEmailRemainUnlinked();
};

void UserMentionLinkifierTest::channelReferenceLinksToTeamRoute()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("See ~roadmap"));

    UserMentionLinkifier::linkifyWithPalette(document, QPalette(), {}, QStringLiteral("acme"));

    const QTextCursor link = document.find(QStringLiteral("~roadmap"));
    QVERIFY(!link.isNull());
    QVERIFY(link.charFormat().isAnchor());
    QCOMPARE(link.charFormat().anchorHref(), QStringLiteral("/acme/channels/roadmap"));
    QCOMPARE(link.charFormat().toolTip(), QStringLiteral("/acme/channels/roadmap"));
}

void UserMentionLinkifierTest::channelReferenceWithoutTeamRemainsPlain()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("See ~roadmap"));

    UserMentionLinkifier::linkifyWithPalette(document, QPalette());

    const QTextCursor link = document.find(QStringLiteral("~roadmap"));
    QVERIFY(!link.isNull());
    QVERIFY(!link.charFormat().isAnchor());
}

void UserMentionLinkifierTest::channelReferenceInCodeRemainsPlain()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("Code: ~roadmap"));

    QTextCursor code = document.find(QStringLiteral("~roadmap"));
    QVERIFY(!code.isNull());
    QTextCharFormat codeFormat;
    codeFormat.setFontFixedPitch(true);
    code.mergeCharFormat(codeFormat);

    UserMentionLinkifier::linkifyWithPalette(document, QPalette(), {}, QStringLiteral("acme"));

    const QTextCursor link = document.find(QStringLiteral("~roadmap"));
    QVERIFY(!link.isNull());
    QVERIFY(!link.charFormat().isAnchor());
}

void UserMentionLinkifierTest::dottedUsernamesLinkImmediatelyWithoutTrailingPunctuation()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("From @login.name to @second.user."));

    UserMentionLinkifier::linkifyWithPalette(document, QPalette());

    for (const QString& username : {QStringLiteral("login.name"),
                                    QStringLiteral("second.user")}) {
        QTextCursor cursor = document.find(QLatin1Char('@') + username);
        QVERIFY(!cursor.isNull());
        cursor.setPosition(cursor.selectionStart() + 2);
        QVERIFY(cursor.charFormat().isAnchor());
        QCOMPARE(cursor.charFormat().anchorHref(),
                 QStringLiteral("mattermost-user:///") + username);
    }

    QTextCursor punctuation(&document);
    punctuation.setPosition(document.toPlainText().length());
    QVERIFY(!punctuation.charFormat().isAnchor());
}

void UserMentionLinkifierTest::mentionFollowingExistingLinkIsNotSuppressed()
{
    QTextDocument document;
    document.setHtml(QStringLiteral(
        "<a href=\"https://example.org\">site</a> @login.name"));
    UserMentionLinkifier::linkifyWithPalette(document, QPalette());

    QTextCursor cursor = document.find(QStringLiteral("@login.name"));
    QVERIFY(!cursor.isNull());
    cursor.setPosition(cursor.selectionStart() + 2);
    QVERIFY(cursor.charFormat().isAnchor());
    QCOMPARE(cursor.charFormat().anchorHref(),
             QStringLiteral("mattermost-user:///login.name"));
}

void UserMentionLinkifierTest::groupAndSpecialMentionsUseSuppliedPalette()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("@Dev.Team @ALL @here @channel"));
    QPalette palette;
    palette.setColor(QPalette::Link, QColor(Qt::cyan));
    palette.setColor(QPalette::Highlight, QColor(Qt::green));
    palette.setColor(QPalette::Text, QColor(Qt::white));
    UserMentionLinkifier::linkifyWithPalette(document, palette,
        {{QStringLiteral("dev.team"), QStringLiteral("group-id")}});
    const auto group = document.find(QStringLiteral("@Dev.Team")).charFormat();
    QCOMPARE(group.anchorHref(), QStringLiteral("mattermost-group:///group-id"));
    QCOMPARE(group.foreground().color(), QColor(Qt::cyan));
    for (const auto& name : {QStringLiteral("@ALL"), QStringLiteral("@here"), QStringLiteral("@channel")}) {
        const auto format = document.find(name).charFormat();
        QVERIFY(!format.isAnchor());
        QCOMPARE(format.foreground().color(), QColor(Qt::white));
        QCOMPARE(format.background().color().green(), 255);
        QVERIFY(format.background().color().alpha() > 0);
    }
}

void UserMentionLinkifierTest::fencedCodeAndEmailRemainUnlinked()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("@literal\nmail@example.org @real"));
    QTextCursor cursor(&document);
    QTextBlockFormat code;
    code.setNonBreakableLines(true);
    cursor.setBlockFormat(code);
    UserMentionLinkifier::linkifyWithPalette(document, QPalette());
    QVERIFY(!document.find(QStringLiteral("@literal")).charFormat().isAnchor());
    QVERIFY(!document.find(QStringLiteral("@example.org")).charFormat().isAnchor());
    QCOMPARE(document.find(QStringLiteral("@real")).charFormat().anchorHref(),
        QStringLiteral("mattermost-user:///real"));
}

QTEST_MAIN(UserMentionLinkifierTest)
#include "UserMentionLinkifierTest.moc"
