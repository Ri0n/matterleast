#include <QtTest>

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include "backend/PostLengthPolicy.h"
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>
#include <QClipboard>
#include <QTimer>
#include <QScopeGuard>

#include <functional>

#include "Settings.h"
#include "chat-area/outgoing-post/MessageTextEditWidget.h"
#include "options/MLOptions.h"

using namespace Mattermost;

namespace {

class ExposedMessageTextEditWidget : public MessageTextEditWidget
{
public:
    using MessageTextEditWidget::MessageTextEditWidget;
    using MessageTextEditWidget::insertFromMimeData;
};

void selectRange(MessageTextEditWidget& editor, int start, int end)
{
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);
}

void selectDocument(MessageTextEditWidget& editor)
{
    QTextCursor cursor = editor.textCursor();
    cursor.select(QTextCursor::Document);
    editor.setTextCursor(cursor);
}

bool interactWithLinkDialog(
    MessageTextEditWidget& editor,
    const std::function<void(QDialog&, QLineEdit&, QLineEdit&,
                             QDialogButtonBox&)>& interact)
{
    bool visited = false;
    QTimer watchdog(&editor);
    watchdog.setSingleShot(true);
    watchdog.setInterval(1500);
    QObject::connect(&watchdog, &QTimer::timeout, &editor, [] {
        if (auto* dialog = qobject_cast<QDialog*>(
                QApplication::activeModalWidget())) {
            dialog->reject();
        }
    });
    QTimer::singleShot(0, &editor, [&] {
        auto* dialog = qobject_cast<QDialog*>(
            QApplication::activeModalWidget());
        if (!dialog
            || dialog->objectName() != QStringLiteral("composerLinkDialog")) {
            return;
        }
        auto* textEdit = dialog->findChild<QLineEdit*>(
            QStringLiteral("composerLinkText"));
        auto* urlEdit = dialog->findChild<QLineEdit*>(
            QStringLiteral("composerLinkUrl"));
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        if (!textEdit || !urlEdit || !buttons) {
            dialog->reject();
            return;
        }
        visited = true;
        interact(*dialog, *textEdit, *urlEdit, *buttons);
        if (dialog->isVisible()) {
            dialog->reject();
        }
    });
    watchdog.start();
    editor.insertLink();
    watchdog.stop();
    return visited;
}

} // namespace

class MessageTextEditWidgetTest : public QObject
{
    Q_OBJECT

private slots:
    void channelSwitchIsReservedOnlyWithSelectedText()
    {
        MessageTextEditWidget editor;
        editor.setPlainText(QStringLiteral("Sample"));
        const auto reserved = [&](Qt::KeyboardModifiers modifiers) {
            QKeyEvent event(QEvent::ShortcutOverride, Qt::Key_K, modifiers);
            event.ignore();
            QApplication::sendEvent(&editor, &event);
            return event.isAccepted();
        };
        QVERIFY(!reserved(Qt::ControlModifier));
        QVERIFY(reserved(Qt::ControlModifier | Qt::AltModifier));
        editor.selectAll();
        QVERIFY(reserved(Qt::ControlModifier));
    }

    void typedClassicSmileysAreReversibleAndSerializeAsShortcodes()
    {
        auto* option = MLOptions::instance()->optionObject<bool>(
            EMOJI_CONVERT_CLASSIC, EMOJI_CONVERT_CLASSIC_DEFAULT);
        const auto old = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(old); });
        option->setValue(true);
        MessageTextEditWidget editor;
        QTest::keyClicks(&editor, ":)");
        QCOMPARE(editor.toPlainText(), QStringLiteral("🙂"));
        QCOMPARE(editor.messageText(), QStringLiteral(":slightly_smiling_face:"));
        QTest::keyClick(&editor, Qt::Key_Backspace);
        QCOMPARE(editor.toPlainText(), QStringLiteral(":)"));
        QCOMPARE(editor.messageText(), QStringLiteral(":)"));

        editor.clear();
        QTest::keyClicks(&editor, "hello :) there");
        QCOMPARE(editor.messageText(), QStringLiteral("hello :slightly_smiling_face: there"));
        selectDocument(editor);
        editor.toggleBold();
        QCOMPARE(editor.messageText(), QStringLiteral("**hello :slightly_smiling_face: there**"));

        editor.clear();
        QTest::keyClicks(&editor, ":smile:");
        QCOMPARE(editor.toPlainText(), QStringLiteral(":smile:"));
        editor.clear();
        QTest::keyClicks(&editor, "` :)`");
        QCOMPARE(editor.toPlainText(), QStringLiteral("` :)`"));
        editor.setPlainText(QStringLiteral("🙂"));
        QCOMPARE(editor.messageText(), QStringLiteral("🙂"));

        const auto persisted = QStringLiteral(":slightly_smiling_face: 🙂 ` :slightly_smiling_face: `");
        editor.setMessageText(persisted);
        QCOMPARE(editor.toPlainText(), QStringLiteral("🙂 🙂 ` :slightly_smiling_face: `"));
        QCOMPARE(editor.messageText(), persisted);
        editor.setMessageText(QStringLiteral(":slightly_smiling_face::slightly_smiling_face:"));
        QCOMPARE(editor.messageText(), QStringLiteral(":slightly_smiling_face::slightly_smiling_face:"));
        editor.clear();
        option->setValue(false);
        QTest::keyClicks(&editor, ":)");
        QCOMPARE(editor.toPlainText(), QStringLiteral(":)"));
    }

    void linkDialogHasWideFieldsAndUsesSelectedText()
    {
        MessageTextEditWidget editor;
        editor.setPlainText(QStringLiteral("Read selected words here"));
        selectRange(editor, 5, 19);

        QVERIFY(interactWithLinkDialog(
            editor, [&](QDialog& dialog, QLineEdit& textEdit,
                        QLineEdit& urlEdit, QDialogButtonBox& buttons) {
            QVERIFY(dialog.width() >= 560);
            QCOMPARE(textEdit.text(), QStringLiteral("selected words"));
            QVERIFY(urlEdit.text().isEmpty());
            auto* ok = buttons.button(QDialogButtonBox::Ok);
            QVERIFY(ok);
            QVERIFY(!ok->isEnabled());

            textEdit.setText(QStringLiteral("The [new] text"));
            urlEdit.setText(QStringLiteral("https://example.org/help?q=1"));
            QVERIFY(ok->isEnabled());
            ok->click();
        }));
        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("Read [The \\[new\\] text]"
                                "(https://example.org/help?q=1) here"));
    }

    void linkDialogEditsTextAndAddress()
    {
        MessageTextEditWidget editor;
        editor.setPlainText(
            QStringLiteral("See [a \\[guide\\]](https://old.example/path)"));
        QTextCursor cursor = editor.textCursor();
        cursor.setPosition(9);
        editor.setTextCursor(cursor);

        QVERIFY(interactWithLinkDialog(
            editor, [&](QDialog& dialog, QLineEdit& textEdit,
                        QLineEdit& urlEdit, QDialogButtonBox& buttons) {
            QCOMPARE(dialog.windowTitle(), QStringLiteral("Edit link"));
            QCOMPARE(textEdit.text(), QStringLiteral("a [guide]"));
            QCOMPARE(urlEdit.text(), QStringLiteral("https://old.example/path"));
            textEdit.setText(QStringLiteral("Updated link title"));
            urlEdit.setText(QStringLiteral("https://new.example/doc"));
            buttons.button(QDialogButtonBox::Ok)->click();
        }));
        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("See [Updated link title](https://new.example/doc)"));
    }

    void linkDialogFallsBackToUrlAndCancelsWithoutEditing()
    {
        MessageTextEditWidget editor;
        editor.setPlainText(QStringLiteral("Visit "));
        editor.moveCursor(QTextCursor::End);

        QVERIFY(interactWithLinkDialog(
            editor, [&](QDialog&, QLineEdit& textEdit, QLineEdit& urlEdit,
                        QDialogButtonBox& buttons) {
            QVERIFY(textEdit.text().isEmpty());
            urlEdit.setText(QStringLiteral("https://example.net/long-path"));
            buttons.button(QDialogButtonBox::Ok)->click();
        }));
        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("Visit [https://example.net/long-path]"
                                "(https://example.net/long-path)"));

        const QString unchanged = editor.toPlainText();
        editor.moveCursor(QTextCursor::End);
        QVERIFY(interactWithLinkDialog(
            editor, [&](QDialog&, QLineEdit& textEdit, QLineEdit& urlEdit,
                        QDialogButtonBox& buttons) {
            textEdit.setText(QStringLiteral("Discard this"));
            urlEdit.setText(QStringLiteral("https://discard.example"));
            buttons.button(QDialogButtonBox::Cancel)->click();
        }));
        QCOMPARE(editor.toPlainText(), unchanged);
    }

    void markdownInlineHelpersWrapSelection()
    {
        MessageTextEditWidget editor;

        editor.setPlainText(QStringLiteral("hello world"));
        selectRange(editor, 6, 11);
        editor.toggleBold();
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello **world**"));
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("world"));

        editor.setPlainText(QStringLiteral("hello world"));
        selectRange(editor, 6, 11);
        editor.toggleItalic();
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello *world*"));
        editor.setPlainText(QStringLiteral("foobar"));
        selectRange(editor, 3, 6);
        editor.toggleItalic();
        QCOMPARE(editor.toPlainText(), QStringLiteral("foo*bar*"));

        editor.setPlainText(QStringLiteral("hello world"));
        selectRange(editor, 6, 11);
        editor.toggleStrikeOut();
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello ~~world~~"));

        editor.setPlainText(QStringLiteral("hello world"));
        selectRange(editor, 6, 11);
        editor.toggleInlineCode();
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello `world`"));
    }

    void emphasisLeavesBoundaryWhitespaceOutsideMarkers()
    {
        MessageTextEditWidget editor;
        const auto input = QStringLiteral(" \tword  with spaces\u2003 ");
        editor.setPlainText(input);
        selectDocument(editor);
        QTest::keyClick(&editor, Qt::Key_I, Qt::ControlModifier);
        QCOMPARE(editor.toPlainText(), QStringLiteral(" \t*word  with spaces*\u2003 "));
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("word  with spaces"));
        editor.undo();
        QCOMPARE(editor.toPlainText(), input);

        editor.setPlainText(QStringLiteral(" hello "));
        selectDocument(editor);
        QTest::keyClick(&editor, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(editor.toPlainText(), QStringLiteral(" **hello** "));
        editor.setPlainText(QStringLiteral(" hello "));
        selectDocument(editor);
        QTest::keyClick(&editor, Qt::Key_X, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(editor.toPlainText(), QStringLiteral(" ~~hello~~ "));

        editor.setPlainText(QStringLiteral(" \t "));
        selectDocument(editor);
        editor.toggleItalic();
        QCOMPARE(editor.toPlainText(), QStringLiteral(" \t "));
        editor.clear();
        editor.toggleItalic();
        QCOMPARE(editor.toPlainText(), QStringLiteral("**"));
        QCOMPARE(editor.textCursor().position(), 1);

        editor.setPlainText(QStringLiteral(" code "));
        selectDocument(editor);
        editor.toggleInlineCode();
        QCOMPARE(editor.toPlainText(), QStringLiteral("` code `"));
    }

    void inlineCodeShortcutWrapsSelection()
    {
        MessageTextEditWidget editor;
        editor.show();
        editor.setFocus();
        editor.setPlainText(QStringLiteral("hello world"));
        selectRange(editor, 6, 11);

        QTest::keyClick(&editor, Qt::Key_C,
                        Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello `world`"));
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("world"));
    }

    void formattingKeyboardShortcuts_data()
    {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("modifiers");
        QTest::addColumn<QString>("input");
        QTest::addColumn<QString>("expected");
        QTest::newRow("bold") << int(Qt::Key_B) << int(Qt::ControlModifier)
            << QStringLiteral("text") << QStringLiteral("**text**");
        QTest::newRow("italic") << int(Qt::Key_I) << int(Qt::ControlModifier)
            << QStringLiteral("text") << QStringLiteral("*text*");
        QTest::newRow("strike") << int(Qt::Key_X) << int(Qt::ControlModifier | Qt::ShiftModifier)
            << QStringLiteral("text") << QStringLiteral("~~text~~");
        QTest::newRow("inline") << int(Qt::Key_C) << int(Qt::ControlModifier | Qt::AltModifier)
            << QStringLiteral("text") << QStringLiteral("`text`");
        QTest::newRow("fenced-single-line") << int(Qt::Key_C) << int(Qt::ControlModifier | Qt::ShiftModifier)
            << QStringLiteral("code") << QStringLiteral("```\ncode\n```");
        QTest::newRow("fenced-multiline") << int(Qt::Key_C) << int(Qt::ControlModifier | Qt::ShiftModifier)
            << QStringLiteral("one\ntwo") << QStringLiteral("```\none\ntwo\n```");
    }

    void formattingKeyboardShortcuts()
    {
        QFETCH(int, key);
        QFETCH(int, modifiers);
        QFETCH(QString, input);
        QFETCH(QString, expected);
        MessageTextEditWidget editor;
        editor.show();
        editor.setFocus();
        editor.setPlainText(input);
        selectDocument(editor);

        QTest::keyClick(&editor, Qt::Key(key), Qt::KeyboardModifiers(modifiers));
        QCOMPARE(editor.toPlainText(), expected);
        QString selected = editor.textCursor().selectedText();
        selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        QCOMPARE(selected, input);
        editor.undo();
        QCOMPARE(editor.toPlainText(), input);
    }

    void editorReservesFormattingShortcutButNotOrdinaryCopy()
    {
        QWidget host;
        auto* layout = new QVBoxLayout(&host);
        auto* editor = new MessageTextEditWidget(&host);
        layout->addWidget(editor);
        QShortcut competing(QKeySequence(QStringLiteral("Ctrl+Shift+C")), &host);
        QSignalSpy activated(&competing, &QShortcut::activated);
        host.show();
        editor->setFocus();
        QApplication::processEvents();
        editor->setPlainText(QStringLiteral("code"));
        selectDocument(*editor);

        QKeyEvent overrideEvent(QEvent::ShortcutOverride, Qt::Key_C,
                                Qt::ControlModifier | Qt::ShiftModifier);
        overrideEvent.ignore();
        QApplication::sendEvent(editor, &overrideEvent);
        QVERIFY(overrideEvent.isAccepted());
        QCOMPARE(editor->toPlainText(), QStringLiteral("code"));
        QTest::keyClick(editor, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(activated.count(), 0);
        QCOMPARE(editor->toPlainText(), QStringLiteral("```\ncode\n```"));

        QTest::keyClick(editor, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("code"));
        QCOMPARE(editor->toPlainText(), QStringLiteral("```\ncode\n```"));
    }

    void prefixOnFirstBlankLineDoesNotSkipIt()
    {
        MessageTextEditWidget editor;
        editor.setPlainText(QStringLiteral("\nnext"));
        selectRange(editor, 0, 0);
        editor.toggleQuote();
        QCOMPARE(editor.toPlainText(), QStringLiteral("> \nnext"));
    }

    void markdownBlockHelpersPrefixSelectedLines()
    {
        MessageTextEditWidget editor;

        editor.setPlainText(QStringLiteral("one\ntwo"));
        selectDocument(editor);
        editor.toggleQuote();
        QCOMPARE(editor.toPlainText(), QStringLiteral("> one\n> two"));

        editor.setPlainText(QStringLiteral("one\ntwo"));
        selectDocument(editor);
        editor.toggleBulletList();
        QCOMPARE(editor.toPlainText(), QStringLiteral("- one\n- two"));

        editor.setPlainText(QStringLiteral("one\ntwo"));
        selectDocument(editor);
        editor.toggleNumberedList();
        QCOMPARE(editor.toPlainText(), QStringLiteral("1. one\n2. two"));
    }

    void fencedCodeHelperWrapsRawMarkdown()
    {
        MessageTextEditWidget editor;
        editor.setPlainText(QStringLiteral("code\nblock"));
        selectDocument(editor);
        editor.toggleCodeBlock();

        QCOMPARE(editor.toPlainText(), QStringLiteral("```\ncode\nblock\n```"));
    }

    void postLimitCountsUnicodeCodePoints()
    {
        using namespace PostLengthPolicy;
        QCOMPARE(maxPostSize(QJsonValue(QStringLiteral("262144"))), 262144);
        QCOMPARE(maxPostSize(QJsonValue(QStringLiteral("0"))), FallbackMaxPostSize);
        const auto emoji = QStringLiteral("🙂");
        QCOMPARE(runeCount(emoji), qsizetype(1));
        QVERIFY(deliveryError(emoji.repeated(64), 64).isEmpty());
        QVERIFY(!deliveryError(emoji.repeated(65), 64).isEmpty());
        QCOMPARE(runeCount(QStringLiteral("Привет") + emoji), qsizetype(7));
        QVERIFY(!pasteExceedsLimit(QString(), QString(), emoji.repeated(16383), 16383));
        QVERIFY(pasteExceedsLimit(QString(), QString(), emoji.repeated(16384), 16383));
        QVERIFY(!pasteExceedsLimit(QStringLiteral("abc"), QStringLiteral("bc"),
                                   QStringLiteral("de"), 3));
        QVERIFY(pasteExceedsLimit(QStringLiteral("abc"), QStringLiteral("b"),
                                  QStringLiteral("de"), 3));
    }

    void pastedUrlWrapsSelectedLabel()
    {
        ExposedMessageTextEditWidget editor;
        editor.setPlainText(QStringLiteral("label"));
        selectDocument(editor);

        QMimeData mimeData;
        mimeData.setText(QStringLiteral("https://example.com/path?q=1"));
        editor.insertFromMimeData(&mimeData);

        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("[label](https://example.com/path?q=1)"));
    }

    void multilinePasteContinuesMarkdownQuote()
    {
        ExposedMessageTextEditWidget editor;
        QMimeData mimeData;

        editor.setPlainText(QStringLiteral("> before "));
        editor.moveCursor(QTextCursor::End);
        mimeData.setText(QStringLiteral("one\ntwo\nthree"));
        editor.insertFromMimeData(&mimeData);
        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("> before one\n> two\n> three"));

        editor.setPlainText(QStringLiteral("> > nested "));
        editor.moveCursor(QTextCursor::End);
        mimeData.setText(QStringLiteral("one\r\ntwo\n"));
        editor.insertFromMimeData(&mimeData);
        QCOMPARE(editor.toPlainText(),
                 QStringLiteral("> > nested one\n> > two\n> > "));

        editor.setPlainText(QStringLiteral("plain "));
        editor.moveCursor(QTextCursor::End);
        mimeData.setText(QStringLiteral("one\ntwo"));
        editor.insertFromMimeData(&mimeData);
        QCOMPARE(editor.toPlainText(), QStringLiteral("plain one\ntwo"));
    }

    void growsAndShrinksWithExplicitLines()
    {
        MessageTextEditWidget editor;
        editor.resize(320, 40);
        editor.show();
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();

        editor.setPlainText(QStringLiteral("first"));
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        const int oneLineHeight = editor.height();
        QVERIFY(oneLineHeight > 0);

        editor.setPlainText(QStringLiteral("first\nsecond"));
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        const int twoLineHeight = editor.height();
        QVERIFY2(twoLineHeight > oneLineHeight,
                 "Adding an explicit second line must increase composer height");

        editor.setPlainText(QStringLiteral("first"));
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        QCOMPARE(editor.height(), oneLineHeight);
    }

    void capsGrowthAtMaximumComposerHeight()
    {
        MessageTextEditWidget editor;
        editor.resize(320, 40);
        editor.show();
        QCoreApplication::processEvents();

        QStringList lines;
        for (int i = 0; i < 100; ++i) {
            lines.push_back(QStringLiteral("line %1").arg(i));
        }
        editor.setPlainText(lines.join(QLatin1Char('\n')));
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();

        QCOMPARE(editor.height(), 300);
    }

    void submitShortcutFollowsLiveOption()
    {
        auto* sendWithCtrlEnter = MLOptions::instance()->optionObject<bool>(
            COMPOSER_SEND_WITH_CTRL_ENTER,
            COMPOSER_SEND_WITH_CTRL_ENTER_DEFAULT);
        const bool previous = sendWithCtrlEnter->value().toBool();

        MessageTextEditWidget editor;
        editor.resize(320, 40);
        editor.show();
        editor.setFocus();
        QSignalSpy submitted(&editor, &MessageTextEditWidget::enterPressed);
        QCoreApplication::processEvents();

        sendWithCtrlEnter->setValue(false);

        editor.setPlainText(QStringLiteral("first"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(submitted.count(), 1);
        QCOMPARE(editor.toPlainText(), QStringLiteral("first"));

        submitted.clear();
        editor.setPlainText(QStringLiteral("first"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(submitted.count(), 0);
        QCOMPARE(editor.toPlainText(), QStringLiteral("first\n"));

        submitted.clear();
        editor.setPlainText(QStringLiteral("first"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(submitted.count(), 0);
        QVERIFY(editor.toPlainText().startsWith(QStringLiteral("first")));
        QVERIFY(editor.toPlainText().size() > QStringLiteral("first").size());

        sendWithCtrlEnter->setValue(true);

        submitted.clear();
        editor.setPlainText(QStringLiteral("first"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(submitted.count(), 0);
        QCOMPARE(editor.toPlainText(), QStringLiteral("first\n"));

        submitted.clear();
        editor.setPlainText(QStringLiteral("first"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(submitted.count(), 1);
        QCOMPARE(editor.toPlainText(), QStringLiteral("first"));

        submitted.clear();
        editor.setPlainText(QStringLiteral("first"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(submitted.count(), 0);
        QVERIFY(editor.toPlainText().startsWith(QStringLiteral("first")));
        QVERIFY(editor.toPlainText().size() > QStringLiteral("first").size());

        sendWithCtrlEnter->setValue(previous);
    }

    void formattingShortcutsChangeVisibilityWithoutChangingPin()
    {
        auto* visible = MLOptions::instance()->optionObject<bool>(
            COMPOSER_FORMATTING_TOOLBAR_VISIBLE, COMPOSER_FORMATTING_TOOLBAR_VISIBLE_DEFAULT);
        auto* pinned = MLOptions::instance()->optionObject<bool>(
            COMPOSER_FORMATTING_TOOLBAR_PINNED, COMPOSER_FORMATTING_TOOLBAR_PINNED_DEFAULT);
        const bool oldVisible = visible->value().toBool();
        const bool oldPinned = pinned->value().toBool();
        MessageTextEditWidget editor;
        editor.show();
        editor.setFocus();
        QApplication::processEvents();

        pinned->setValue(true);
        visible->setValue(true);
        QTest::keyClick(&editor, Qt::Key_Down, Qt::ControlModifier);
        const bool hidden = !visible->value().toBool();
        const bool stillPinnedAfterHide = pinned->value().toBool();
        QTest::keyClick(&editor, Qt::Key_Up, Qt::ControlModifier);
        const bool shown = visible->value().toBool();
        const bool stillPinnedAfterShow = pinned->value().toBool();

        visible->setValue(oldVisible);
        pinned->setValue(oldPinned);
        QVERIFY(hidden);
        QVERIFY(shown);
        QVERIFY(stillPinnedAfterHide);
        QVERIFY(stillPinnedAfterShow);
    }

    void completesAtMentionWithoutReplacingSurroundingMessage()
    {
        QWidget host;
        host.resize(760, 480);

        MessageTextEditWidget editor(&host);
        editor.setGeometry(120, 400, 360, 40);

        InteractiveTextEdit::CompletionRule rule;
        rule.prefix = QStringLiteral("@");
        rule.provider = [] {
            InteractiveTextEdit::CompletionCandidate alice;
            alice.displayText = QStringLiteral("Alice Example");
            alice.insertText = QStringLiteral("alice");
            alice.detailText = QStringLiteral("@alice");
            alice.filterKeys = QStringList {QStringLiteral("Example")};
            return QVector<InteractiveTextEdit::CompletionCandidate> {alice};
        };
        editor.setCompletionRules({std::move(rule)});

        host.show();
        editor.show();
        editor.setFocus();
        QCoreApplication::processEvents();

        QTest::keyClicks(&editor, QStringLiteral("hello @exa"));
        QCoreApplication::processEvents();
        QVERIFY(!editor.completionPopupVisible());

        QTest::qWait(350);
        QCoreApplication::processEvents();
        QVERIFY(editor.completionPopupVisible());

        auto* overlay =
            host.findChild<QListView*>(QStringLiteral("completionOverlay"));
        QVERIFY(overlay);
        QVERIFY(overlay->isVisible());
        QVERIFY(!overlay->isWindow());
        QCOMPARE(overlay->window(), static_cast<QWidget*>(&host));
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(&editor));

        const QRect caret = editor.cursorRect();
        const QPoint caretTop =
            editor.viewport()->mapTo(&host, caret.topLeft());
        const QPoint caretBottom =
            editor.viewport()->mapTo(&host, caret.bottomLeft());
        const QRect overlayRect = overlay->geometry();
        QVERIFY2(overlayRect.bottom() <= caretTop.y()
                     || overlayRect.top() >= caretBottom.y(),
                 "Completion overlay must stay adjacent to the caret, not cover it");

        // Accepting a completion edits the document synchronously. That emits
        // textChanged before acceptCompletion() returns, so listeners are free
        // to invalidate completion state/rules during the insertion. The
        // acceptance path must use a snapshot rather than reading live state
        // after insertText().
        bool invalidatedRules = false;
        connect(&editor, &QTextEdit::textChanged, &editor, [&] {
            if (!invalidatedRules) {
                invalidatedRules = true;
                editor.clearCompletionRules();
            }
        });

        QTest::keyClick(&editor, Qt::Key_Return);
        QCoreApplication::processEvents();
        QVERIFY(invalidatedRules);
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello @alice "));
    }

    void completionStaysHiddenWhileBackspaceRepeats()
    {
        QWidget host;
        host.resize(760, 480);

        MessageTextEditWidget editor(&host);
        editor.setGeometry(120, 400, 360, 40);

        InteractiveTextEdit::CompletionRule rule;
        rule.prefix = QStringLiteral("@");
        rule.provider = [] {
            QVector<InteractiveTextEdit::CompletionCandidate> result;
            for (const QString& name : {
                     QStringLiteral("alice"),
                     QStringLiteral("alex"),
                     QStringLiteral("alfred")}) {
                InteractiveTextEdit::CompletionCandidate candidate;
                candidate.displayText = name;
                candidate.insertText = name;
                candidate.detailText = QStringLiteral("@") + name;
                result.push_back(std::move(candidate));
            }
            return result;
        };
        editor.setCompletionRules({std::move(rule)});

        host.show();
        editor.show();
        editor.setFocus();
        QCoreApplication::processEvents();

        QTest::keyClicks(&editor, QStringLiteral("@alice"));
        QTest::qWait(350);
        QCoreApplication::processEvents();
        QVERIFY(editor.completionPopupVisible());

        auto* overlay =
            host.findChild<QListView*>(QStringLiteral("completionOverlay"));
        QVERIFY(overlay);
        QVERIFY(!overlay->isWindow());
        QVERIFY(QApplication::activePopupWidget() == nullptr);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(&editor));

        auto sendKey = [](QWidget* target,
                          QEvent::Type type,
                          bool autoRepeat) {
            QKeyEvent event(
                type, Qt::Key_Backspace, Qt::NoModifier,
                QString(), autoRepeat, 1);
            QCoreApplication::sendEvent(target, &event);
        };

        // One physical key hold: initial press, repeated auto-repeat presses,
        // then a single final release. Every event is routed to whichever
        // widget actually has focus at that moment.
        QWidget* target = QApplication::focusWidget();
        QVERIFY(target);
        sendKey(target, QEvent::KeyPress, false);
        QCoreApplication::processEvents();
        QCOMPARE(editor.toPlainText(), QStringLiteral("@alic"));
        QVERIFY(!editor.completionPopupVisible());

        for (int i = 0; i < 3; ++i) {
            QTest::qWait(75);
            target = QApplication::focusWidget();
            QCOMPARE(target, static_cast<QWidget*>(&editor));
            sendKey(target, QEvent::KeyPress, true);
            QCoreApplication::processEvents();
            QVERIFY(!editor.completionPopupVisible());
        }

        QCOMPARE(editor.toPlainText(), QStringLiteral("@a"));

        target = QApplication::focusWidget();
        QCOMPARE(target, static_cast<QWidget*>(&editor));
        sendKey(target, QEvent::KeyRelease, false);

        QTest::qWait(350);
        QCoreApplication::processEvents();
        QVERIFY(editor.completionPopupVisible());
        QVERIFY(!overlay->isWindow());
        QVERIFY(QApplication::activePopupWidget() == nullptr);
        QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(&editor));
    }

    void completionQueryChangesAreDeduplicatedAndCancelled()
    {
        MessageTextEditWidget editor;
        QStringList queries;

        InteractiveTextEdit::CompletionRule rule;
        rule.prefix = QStringLiteral("@");
        rule.provider = [] {
            InteractiveTextEdit::CompletionCandidate alice;
            alice.displayText = QStringLiteral("Alice Example");
            alice.insertText = QStringLiteral("alice");
            alice.detailText = QStringLiteral("@alice");
            return QVector<InteractiveTextEdit::CompletionCandidate> {alice};
        };
        rule.queryChanged = [&queries](const QString& query) {
            queries.push_back(query);
        };
        editor.setCompletionRules({std::move(rule)});
        editor.resize(360, 40);
        editor.show();
        editor.setFocus();
        QCoreApplication::processEvents();

        QTest::keyClicks(&editor, QStringLiteral("@al"));
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();

        QCOMPARE(queries.count(QStringLiteral("al")), 1);
        QCOMPARE(queries.constLast(), QStringLiteral("al"));

        // An asynchronous provider refresh for the same query must only rebuild
        // the popup; it must not look like another user query and retrigger I/O.
        editor.refreshCompletions();
        editor.refreshCompletions();
        QCoreApplication::processEvents();
        QCOMPARE(queries.count(QStringLiteral("al")), 1);

        QTest::keyClick(&editor, Qt::Key_Space);
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        QVERIFY(!queries.isEmpty());
        QCOMPARE(queries.constLast(), QString());
    }
};

QTEST_MAIN(MessageTextEditWidgetTest)

#include "MessageTextEditWidgetTest.moc"
