#include <QtTest/QtTest>

#include <QPalette>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>

#include "chat-area/post/UserMentionLinkifier.h"
#include "navigation/MattermostUrlRouter.h"

using namespace Mattermost;

class UserMentionLinkifierTest final : public QObject
{
    Q_OBJECT

private slots:
    void channelReferenceLinksToTeamRoute();
    void channelReferenceWithoutTeamUsesSemanticRoute();
    void channelReferenceInCodeRemainsPlain();
    void generatedChannelRoutesStayAccountRelative();
    void dottedUsernamesLinkImmediatelyWithoutTrailingPunctuation();
    void displayNamesPreserveCanonicalTargetsAndExplicitLinks();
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

void UserMentionLinkifierTest::channelReferenceWithoutTeamUsesSemanticRoute()
{
    QTextDocument document;
    document.setPlainText(QStringLiteral("See ~roadmap"));

    UserMentionLinkifier::linkifyWithPalette(document, QPalette());

    const QTextCursor link = document.find(QStringLiteral("~roadmap"));
    QVERIFY(!link.isNull());
    QVERIFY(link.charFormat().isAnchor());
    QCOMPARE(link.charFormat().anchorHref(), QStringLiteral("mattermost-channel:///roadmap"));
}

void UserMentionLinkifierTest::generatedChannelRoutesStayAccountRelative()
{
    using Kind = MattermostUrlRoute::Kind;
    const QUrl prefixed(QStringLiteral("https://example.test/chat"));
    const auto qualified = MattermostUrlRouter::classify(QUrl(QStringLiteral("/acme/channels/roadmap")), prefixed);
    QCOMPARE(int(qualified.kind), int(Kind::Channel));
    QCOMPARE(qualified.teamName, QStringLiteral("acme"));
    const auto unqualified = MattermostUrlRouter::classify(QUrl(QStringLiteral("mattermost-channel:///roadmap")), QUrl());
    QCOMPARE(int(unqualified.kind), int(Kind::Channel));
    QVERIFY(unqualified.teamName.isEmpty());
    QCOMPARE(unqualified.target, QStringLiteral("roadmap"));
    QCOMPARE(int(MattermostUrlRouter::classify(QUrl(QStringLiteral("https://other.test/chat/acme/channels/roadmap")), prefixed).kind), int(Kind::External));
    QCOMPARE(int(MattermostUrlRouter::classify(QUrl(QStringLiteral("mattermost-channel://other.test/roadmap")), prefixed).kind), int(Kind::External));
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

void UserMentionLinkifierTest::displayNamesPreserveCanonicalTargetsAndExplicitLinks()
{
    QTextDocument document;
    document.setHtml(QStringLiteral(
        "<p>@login.name. @LOGIN.NAME <a href=\"mattermost-user:///login.name\">@login.name</a> "
        "@group @here <span style=\"font-family:monospace;\">literal</span></p>"));
    UserMentionLinkifier::linkifyWithPalette(document, QPalette(),
        {{QStringLiteral("group"), QStringLiteral("group-id")}});
    QCOMPARE(UserMentionLinkifier::userMentions(document),
             QStringList{QStringLiteral("login.name")});
    QVERIFY(UserMentionLinkifier::setUserDisplayName(document, QStringLiteral("LOGIN.NAME"),
                                                   QStringLiteral("User A <&>")));
    QCOMPARE(document.toPlainText(),
        QStringLiteral("@User A <&>. @User A <&> @login.name @group @here literal"));
    QCOMPARE(document.find(QStringLiteral("@User A <&>")).charFormat().anchorHref(),
             QStringLiteral("mattermost-user:///login.name"));
    QVERIFY(!UserMentionLinkifier::setUserDisplayName(document, QStringLiteral("login.name"),
                                                    QStringLiteral("User A <&>")));
    QVERIFY(UserMentionLinkifier::setUserDisplayName(document, QStringLiteral("login.name"),
                                                   QStringLiteral("User B")));
    QVERIFY(document.toPlainText().contains(QStringLiteral("@User B. @User B @login.name")));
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
