#include <QtTest>

#include <cmath>

#include <QAbstractButton>
#include <QApplication>
#include <QAction>
#include <QBuffer>
#include <QClipboard>
#include <QEnterEvent>
#include <QMenu>
#include <QAbstractTextDocumentLayout>
#include <QFontMetrics>
#include <QFontDatabase>
#include <QImage>
#include <QLayout>
#include <QMouseEvent>
#include <QMovie>
#include <QPaintEvent>
#include "AnimatedEmojiFixture.h"
#include "qiteanimation.h"
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QTextOption>
#include <QToolButton>
#include <QWheelEvent>

#include "Settings.h"
#include "backend/emoji/EmojiRegistry.h"
#include "chat-area/post/MessageContentWidget.h"
#include "chat-area/post/MessageFormatter.h"
#include "chat-area/post/UserMentionLinkifier.h"
#include "options/MLOptions.h"

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
#include "qsourcehighliter.h"
#endif

using namespace Mattermost;

namespace {

int renderedLineCount(QTextBrowser& browser, int width)
{
    browser.resize(width, 100);
    browser.document()->setTextWidth(width);
    browser.document()->documentLayout()->documentSize();

    int count = 0;
    for (QTextBlock block = browser.document()->begin(); block.isValid(); block = block.next()) {
        if (const QTextLayout* layout = block.layout()) {
            count += layout->lineCount();
        }
    }
    return count;
}

void showAndSettle(QWidget& widget, const QSize& size = QSize(240, 200))
{
    widget.resize(size);
    widget.show();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
}

QTextImageFormat firstImageFormat(const QTextBrowser& browser)
{
    for (QTextBlock block = browser.document()->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (fragment.isValid() && fragment.charFormat().isImageFormat()) {
                return fragment.charFormat().toImageFormat();
            }
        }
    }
    return {};
}

qreal firstImageWidth(const QTextBrowser& browser)
{
    return firstImageFormat(browser).width();
}

qreal emojiPointSize(const QTextBrowser& browser, const QString& emoji)
{
    const int position = browser.document()->toPlainText().indexOf(emoji);
    if (position < 0) {
        return -1.0;
    }

    QTextCursor cursor(browser.document());
    cursor.setPosition(position + emoji.size());
    qreal size = cursor.charFormat().fontPointSize();
    if (size <= 0.0) {
        size = browser.document()->defaultFont().pointSizeF();
    }
    return size;
}

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
qreal firstRenderedLineHeight(const QTextBlock& block)
{
    const QTextLayout* layout = block.layout();
    if (!layout || layout->lineCount() == 0) {
        return -1.0;
    }
    return layout->lineAt(0).height();
}

#endif

} // namespace

class MessageContentWidgetTest : public QObject
{
    Q_OBJECT

private slots:
    void bubbleMeasurementDoesNotRelayoutDisplayedDocument()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("Mixed text and **bold text**. Съешь ещё этих мягких французских булок. ").repeated(8));
        showAndSettle(widget, QSize(300, 800));
        auto* browser = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        const auto oldWidth = browser->document()->textWidth();
        const auto oldHeight = browser->document()->size().height();
        QSignalSpy layoutChanges(browser->document()->documentLayout(),
                                 &QAbstractTextDocumentLayout::documentSizeChanged);
        const int narrow = MessageContentWidget::bubbleTextWidth(widget.font(), &widget, 40);
        const int wide = MessageContentWidget::bubbleTextWidth(widget.font(), &widget, 100);
        QVERIFY(wide > narrow);
        const int first = widget.bubbleWidthHint(narrow);
        QVERIFY(first > 0 && first <= narrow);
        const int second = widget.bubbleWidthHint(wide);
        QVERIFY(second > first && second <= wide);
        QCOMPARE(widget.bubbleWidthHint(narrow), first);
        QCOMPARE(browser->document()->textWidth(), oldWidth);
        QCOMPARE(browser->document()->size().height(), oldHeight);
        QCOMPARE(layoutChanges.count(), 0);
    }

    void wrappedProseCannotScrollIndependently()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("One two three four five six seven eight. ").repeated(20));
        showAndSettle(widget, QSize(240, 200));
        auto* browser = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        // Force the condition Qt can temporarily enter while a row is reflowing.
        auto* bar = browser->verticalScrollBar();
        bar->setRange(0, 100);
        bar->setValue(40);
        QCOMPARE(bar->value(), 0);
        QWheelEvent wheel(QPointF(10, 10), QPointF(browser->viewport()->mapToGlobal(QPoint(10, 10))),
                          QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(browser->viewport(), &wheel);
        QCOMPARE(bar->value(), 0);
    }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void proseBeforeCodePreservesOnlyExplicitBlankLines()
    {
        for (int breaks : {1, 2}) {
            MessageContentWidget widget;
            widget.setMessage(QStringLiteral("**Line A**") + QString(breaks, '\n')
                              + QStringLiteral("```cpp\na\n\nb\n```"));
            showAndSettle(widget, QSize(480, 320));
            auto* prose = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
            auto* code = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
            QVERIFY(prose && code);
            QCOMPARE(prose->document()->blockCount(), 1);
            QCOMPARE(prose->toPlainText(), breaks == 1 ? QStringLiteral("Line A") : QStringLiteral("Line A\n"));
            QCOMPARE(code->toPlainText(), QStringLiteral("a\n\nb"));
        }
    }

    void blankLineAfterCodeKeepsTheNextBlockIntact()
    {
        for (const auto& gap : {QString(), QStringLiteral("\n"), QStringLiteral(" \t\n\n")}) {
            MessageContentWidget widget;
            widget.setMessage(QStringLiteral("```cpp\nint n;\n```\n") + gap + QStringLiteral("**Line B**"));
            showAndSettle(widget, QSize(480, 320));
            auto* prose = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
            auto* code = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
            QVERIFY(prose && code);
            QCOMPARE(code->toPlainText(), QStringLiteral("int n;"));
            QCOMPARE(prose->document()->blockCount(), gap.isEmpty() ? 1 : 2);
            QCOMPARE(prose->document()->lastBlock().text(), QStringLiteral("Line B"));
            if (!gap.isEmpty()) QVERIFY(prose->document()->begin().text().trimmed().isEmpty());
        }
    }

    void blankLineSeparatesCodeBlocks()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("```cpp\nfirst\n```\n\n```sh\nsecond\n```"));
        showAndSettle(widget, QSize(480, 320));
        const auto blocks = widget.findChildren<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QCOMPARE(blocks.size(), 2);
        QCOMPARE(blocks.first()->toPlainText(), QStringLiteral("first"));
        QCOMPARE(blocks.last()->toPlainText(), QStringLiteral("second"));
        QCOMPARE(widget.layout()->count(), 3);
        QVERIFY(widget.layout()->itemAt(1)->sizeHint().height() > 0);
    }

    void blankLinesCollapseOnlyInProse()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("one\ntwo\n\n\nthree\n```\na\n\n\nb\n```"));
        showAndSettle(widget, QSize(480, 320));
        auto* prose = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        auto* code = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(prose && code);
        QCOMPARE(prose->toPlainText().trimmed(), QStringLiteral("one\ntwo\n\nthree"));
        QCOMPARE(code->toPlainText(), QStringLiteral("a\n\n\nb"));
    }

    void codeOverlayDoesNotAffectLayoutAndCopiesFullSource()
    {
        MessageContentWidget widget;
        const QString code = QStringLiteral("int value = 42;\n").repeated(30).trimmed();
        widget.setMessage(QStringLiteral("```cpp\n") + code + QStringLiteral("\n```"));
        showAndSettle(widget, QSize(400, 300));
        auto* editor = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        auto* tools = widget.findChild<QWidget*>(QStringLiteral("codeBlockActions"));
        auto* copy = widget.findChild<QToolButton*>(QStringLiteral("codeBlockCopy"));
        auto* open = widget.findChild<QToolButton*>(QStringLiteral("codeBlockOpen"));
        auto* options = widget.findChild<QToolButton*>(QStringLiteral("codeBlockOptions"));
        auto* expand = widget.findChild<QToolButton*>(QStringLiteral("codeBlockExpand"));
        QVERIFY(editor && tools && copy && open && options && expand);
        QCOMPARE(tools->parentWidget(), editor);
        // Simulate leaving the overlay to avoid depending on the native pointer.
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(tools, &leave);
        QVERIFY(!copy->isHidden());
        QVERIFY(open->isHidden() && options->isHidden() && expand->isHidden());
        const auto before = widget.sizeHint();
        const auto editorSize = editor->size();
        QSignalSpy changes(&widget, &MessageContentWidget::dimensionsChanged);
        QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
        QCoreApplication::sendEvent(tools, &enter);
        QVERIFY(!open->isHidden() && !options->isHidden() && !expand->isHidden());
        QCOMPARE(widget.sizeHint(), before);
        QCOMPARE(editor->size(), editorSize);
        QCOMPARE(changes.count(), 0);
        copy->click();
        QCOMPARE(QApplication::clipboard()->text(), editor->toPlainText());
        QVERIFY(QApplication::clipboard()->text().contains(QStringLiteral("int value")));
        QVERIFY(editor->document()->blockCount() >= 30);
        QCOMPARE(editor->toPlainText().trimmed(), code);
        QCoreApplication::sendEvent(tools, &leave);
        QVERIFY(open->isHidden() && expand->isHidden());
        QCOMPARE(widget.sizeHint(), before);
    }

    void codeOptionsFormatAndRestoreSource()
    {
        MessageContentWidget widget;
        const QString original = QStringLiteral("{\"items\":[1,2,3]}");
        widget.setMessage(QStringLiteral("```json\n") + original + QStringLiteral("\n```"));
        showAndSettle(widget, QSize(400, 300));
        auto* editor = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        auto* options = widget.findChild<QToolButton*>(QStringLiteral("codeBlockOptions"));
        QVERIFY(editor && options && options->menu());
        const QString source = editor->toPlainText();
        auto* menu = options->menu();
        // Populate on demand, without invoking a native popup in offscreen CI.
        menu->aboutToShow();
        auto actionByText = [menu](const QString& name) -> QAction* {
            for (auto* action : menu->actions())
                if (action->text() == name)
                    return action;
            return nullptr;
        };
        auto* format = actionByText(MessageContentWidget::tr("Format for reading"));
        QVERIFY(format && format->isEnabled());
        format->trigger();
        QVERIFY(editor->toPlainText().contains(QLatin1Char('\n')));
        menu->aboutToHide();
        menu->aboutToShow();
        auto* restore = actionByText(MessageContentWidget::tr("Show original"));
        QVERIFY(restore);
        restore->trigger();
        QCOMPARE(editor->toPlainText(), source);
        auto* wrap = actionByText(MessageContentWidget::tr("Wrap long lines"));
        QVERIFY(wrap && wrap->isCheckable());
        wrap->trigger();
        QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        menu->aboutToHide();
    }

    void expandedCodeFitsLastLine()
    {
        MessageContentWidget widget;
        QFont font = widget.font();
        font.setPointSizeF(10.5);
        widget.setFont(font);
        widget.setMessage(QStringLiteral("```cpp\n") + QStringLiteral("int value = 42;\n").repeated(120)
                          + QString(160, QLatin1Char('x')) + QStringLiteral("\nlast_line_gyp\n```"));
        showAndSettle(widget, QSize(320, 300));
        auto* editor = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        auto* more = widget.findChild<QToolButton*>(QStringLiteral("codeBlockExpand"));
        auto* options = widget.findChild<QToolButton*>(QStringLiteral("codeBlockOptions"));
        QVERIFY(editor && more && options && options->menu());
        more->click();
        const auto fits = [editor] {
            QTextCursor end(editor->document());
            end.movePosition(QTextCursor::End);
            return editor->verticalScrollBar()->value() == 0
                && editor->cursorRect(end).bottom() + editor->document()->documentMargin()
                    < editor->viewport()->height();
        };
        QTRY_VERIFY(editor->horizontalScrollBar()->maximum() > 0);
        QTRY_VERIFY(fits());
        auto* menu = options->menu();
        menu->aboutToShow();
        for (auto* action : menu->actions())
            if (action->text() == MessageContentWidget::tr("Wrap long lines")) action->trigger();
        menu->aboutToHide();
        QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QTRY_COMPARE(editor->horizontalScrollBar()->maximum(), 0);
        QTRY_VERIFY(fits());
    }

    void longCodeCanExpandWithoutVerticalScrolling()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("```cpp\n") + QStringLiteral("int value = 42;\n").repeated(30)
                          + QStringLiteral("```"));
        showAndSettle(widget, QSize(300, 200));
        auto* editor = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        auto* more = widget.findChild<QToolButton*>(QStringLiteral("codeBlockExpand"));
        auto* open = widget.findChild<QToolButton*>(QStringLiteral("codeBlockOpen"));
        auto* continuation = widget.findChild<QAbstractButton*>(QStringLiteral("codeBlockContinuation"));
        QVERIFY(editor && more && open && continuation);
        QTRY_VERIFY(!continuation->isHidden());
        const int compact = editor->height();
        QVERIFY(editor->document()->blockCount() >= 30);
        QCOMPARE(continuation->text(), MessageContentWidget::tr("%n more lines", nullptr,
            editor->document()->blockCount() - 12));
        QVERIFY(editor->viewport()->geometry().contains(continuation->geometry()));
        const QSize beforeHover = widget.sizeHint();
        QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
        QCoreApplication::sendEvent(continuation, &enter);
        QCOMPARE(widget.sizeHint(), beforeHover);
        editor->verticalScrollBar()->setValue(editor->verticalScrollBar()->maximum());
        QCOMPARE(editor->verticalScrollBar()->value(), 0);
        continuation->click();
        QTRY_VERIFY(editor->height() > compact);
        QVERIFY(continuation->isHidden());
        QVERIFY(more->isChecked());
        more->click();
        QTRY_COMPARE(editor->height(), compact);
        QVERIFY(!continuation->isHidden());

        widget.setMessage(QStringLiteral("```cpp\nint value = 42;\n```"));
        showAndSettle(widget, QSize(300, 200));
        continuation = widget.findChild<QAbstractButton*>(QStringLiteral("codeBlockContinuation"));
        QVERIFY(continuation);
        QVERIFY(continuation->isHidden());
    }
#endif

    void hiddenInlineImageDoesNotRequestPreview()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        MessageContentWidget widget;
        const QString fileId = QStringLiteral("attached-image");
        int requests = 0;
        const auto load = [&requests](const QString&, bool, MessageContentWidget::InlineImageDataCallback) {
            ++requests;
        };
        widget.setInlineAttachmentContext({fileId}, load, false);
        widget.setMessage(QStringLiteral("Before ![Image](/api/v4/files/attached-image) after"));
        QCOMPARE(requests, 0);
        QVERIFY(widget.inlineAttachmentFileIds().isEmpty());
        const auto* browser = widget.findChild<QTextBrowser*>();
        QVERIFY(browser);
        QVERIFY(firstImageFormat(*browser).name().isEmpty());
        widget.setInlineAttachmentContext({fileId}, load, true);
        QCOMPARE(requests, 0);
        QVERIFY(widget.inlineAttachmentFileIds().contains(fileId));
        showAndSettle(widget);
        QTRY_COMPARE(requests, 1);
#else
        QSKIP("Requires Qt Markdown");
#endif
    }

    void largeInlineImageFitsWithoutRefetching()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        QImage image(1920, 1080, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QBuffer png;
        QVERIFY(png.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&png, "PNG"));

        int requests = 0;
        MessageContentWidget widget;
        widget.setInlineAttachmentContext({QStringLiteral("large-image")},
            [&](const QString&, bool thumbnail, MessageContentWidget::InlineImageDataCallback done) {
                ++requests;
                QVERIFY(!thumbnail);
                done(png.data());
            });
        widget.setMessage(QStringLiteral("![Image](/api/v4/files/large-image)"));
        showAndSettle(widget, QSize(420, 350));
        auto* browser = widget.findChild<QTextBrowser*>();
        QVERIFY(browser);
        const QUrl url(firstImageFormat(*browser).name());
        QVERIFY(!url.isEmpty());
        const auto preview = [&] {
            return browser->document()->resource(QTextDocument::ImageResource, url).value<QImage>();
        };
        QTRY_VERIFY(!preview().isNull());
        QVERIFY(preview().width() <= browser->viewport()->width());
        QCOMPARE(preview().pixelColor(0, 0), QColor(Qt::blue));
        widget.resize(600, 380);
        QCoreApplication::processEvents();
        QCOMPARE(requests, 1);
#else
        QSKIP("Requires Qt Markdown");
#endif
    }

    void repeatedInlineImageReflowsEachParagraphOnceLoaded()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        int requests = 0;
        MessageContentWidget::InlineImageDataCallback complete;
        MessageContentWidget widget;
        widget.setInlineAttachmentContext({QStringLiteral("repeated")},
            [&](const QString&, bool, MessageContentWidget::InlineImageDataCallback done) {
                ++requests;
                complete = std::move(done);
            });
        widget.setMessage(QStringLiteral("![A](/api/v4/files/repeated)\n\nMiddle\n\n![B](/api/v4/files/repeated)"));
        showAndSettle(widget, QSize(460, 480));
        QTRY_VERIFY(bool(complete));
        auto* browser = widget.findChild<QTextBrowser*>();
        QVERIFY(browser);
        auto* doc = browser->document();
        QVERIFY(doc->blockCount() >= 3);
        browser->setTextCursor(doc->find(QStringLiteral("Middle")));
        const auto height = [doc](const QTextBlock& block) {
            return doc->documentLayout()->blockBoundingRect(block).height();
        };
        const auto middle = doc->find(QStringLiteral("Middle")).block();
        const auto middleHeight = height(middle);
        QImage image(120, 96, QImage::Format_RGB32);
        image.fill(Qt::green);
        QBuffer data;
        QVERIFY(data.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&data, "PNG"));
        complete(data.data());
        QTRY_VERIFY(height(doc->firstBlock()) >= 96);
        QTRY_VERIFY(height(doc->lastBlock()) >= 96);
        QCOMPARE(height(middle), middleHeight);
        QCOMPARE(browser->textCursor().selectedText(), QStringLiteral("Middle"));
        QCOMPARE(requests, 1);
#else
        QSKIP("Requires Qt Markdown");
#endif
    }

    void backgroundInlinePreviewWaitsForVisibleWindow()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        QWidget window;
        MessageContentWidget widget(&window);
        widget.show();
        const QString oldId = QStringLiteral("old-image");
        const QString newId = QStringLiteral("new-image");
        QList<QPair<QString, bool>> requests;
        MessageContentWidget::InlineImageDataCallback complete;
        widget.setInlineAttachmentContext({oldId, newId},
            [&](const QString& id, bool thumbnail, MessageContentWidget::InlineImageDataCallback callback) {
                requests.append(qMakePair(id, thumbnail));
                complete = std::move(callback);
            });

        // A hidden view can be updated multiple times. Only its current
        // content should request a preview when presented.
        widget.setMessage(QStringLiteral("![Image](/api/v4/files/old-image)"));
        QCoreApplication::processEvents();
        widget.setMessage(QStringLiteral("![Image](/api/v4/files/new-image)"));
        QCoreApplication::processEvents();
        QVERIFY(requests.isEmpty());

        showAndSettle(window);
        QTRY_COMPARE(requests.size(), 1);
        QCOMPARE(requests.first().first, newId);
        QVERIFY(!requests.first().second);
        QVERIFY(complete);

        // A failed in-flight preview must not initiate the thumbnail
        // fallback in the background. Restoring resumes the pending stage.
        window.showMinimized();
        QCoreApplication::processEvents();
        QVERIFY(window.isMinimized());
        auto callback = std::move(complete);
        callback({});
        QCoreApplication::processEvents();
        QCOMPARE(requests.size(), 1);
        window.showNormal();
        QTRY_COMPARE(requests.size(), 2);
        QCOMPARE(requests.last().first, newId);
        QVERIFY(requests.last().second);

        // Hiding the parent again also gates a newly arriving message.
        window.hide();
        widget.setMessage(QStringLiteral("![Image](/api/v4/files/old-image)"));
        QCoreApplication::processEvents();
        QCOMPARE(requests.size(), 2);
        window.show();
        QTRY_COMPARE(requests.size(), 3);
        QCOMPARE(requests.last().first, oldId);
#else
        QSKIP("Requires Qt Markdown");
#endif
    }

    void longQuoteCanExpandInPlaceAndKeepsWheelInTimeline()
    {
        MessageContentWidget widget;
        const QString quotedText = QStringLiteral("> ") + QString(1800, QLatin1Char('x'));
        widget.setMessage(quotedText + QStringLiteral("\n\nText after quote"));
        showAndSettle(widget, QSize(320, 1600));

        auto* quote = widget.findChild<QTextBrowser*>(
            QStringLiteral("messageQuoteRichText"));
        auto* toggle = widget.findChild<QToolButton*>(
            QStringLiteral("quotedPostShowMore"));
        QVERIFY(quote);
        QVERIFY(toggle);
        QVERIFY(quote->document()->toPlainText().size() >= 1800);
        QTRY_VERIFY(quote->viewport()->width() > 100);
        QTRY_VERIFY(!toggle->isHidden());
        const int collapsedHeight = quote->height();
        QVERIFY(collapsedHeight <= 4 * quote->fontMetrics().lineSpacing() + 2);
        QCOMPARE(toggle->text(), QStringLiteral("Show more…"));

        QSignalSpy changed(&widget, &MessageContentWidget::dimensionsChanged);
        QTest::mouseClick(toggle, Qt::LeftButton);
        QTRY_VERIFY(quote->height() > collapsedHeight);
        QCOMPARE(toggle->text(), QStringLiteral("Show less"));
        QTRY_VERIFY(changed.count() > 0);
        QVERIFY(quote->document()->toPlainText().endsWith(QString(1800, QLatin1Char('x'))));
        // The full formatted text is still present after expanding; the
        // shared preview measures a clone because QTextBrowser's live document
        // can have transient widths during resize on Qt 5.
        QCOMPARE(quote->verticalScrollBar()->value(), 0);

        QWheelEvent wheel(
            QPointF(10, 10),
            QPointF(quote->viewport()->mapToGlobal(QPoint(10, 10))),
            QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
            Qt::ScrollUpdate, false);
        QApplication::sendEvent(quote->viewport(), &wheel);
        QCOMPARE(quote->verticalScrollBar()->value(), 0);

        changed.clear();
        QTest::mouseClick(toggle, Qt::LeftButton);
        QTRY_COMPARE(quote->height(), collapsedHeight);
        QCOMPARE(toggle->text(), QStringLiteral("Show more…"));
        QTRY_VERIFY(changed.count() > 0);
        QCOMPARE(quote->verticalScrollBar()->value(), 0);
    }

    void quoteParagraphsSeparatedByBlankLinesShareOneBar()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral(
            "Intro\n> First paragraph.\n> Its continuation.\n\n"
            "> Second paragraph.\n> Last words are still visible.\n\nOutro"));
        showAndSettle(widget, QSize(360, 500));

        const auto quotes = widget.findChildren<QTextBrowser*>(
            QStringLiteral("messageQuoteRichText"));
        QCOMPARE(quotes.size(), 1);
        QVERIFY(quotes.first()->document()->toPlainText().contains(
            QStringLiteral("First paragraph.")));
        QVERIFY(quotes.first()->document()->toPlainText().contains(
            QStringLiteral("Last words are still visible.")));

        const auto bars = widget.findChildren<QWidget*>(
            QStringLiteral("messageQuoteBar"));
        QCOMPARE(bars.size(), 1);
        QTRY_VERIFY(bars.first()->height() >= quotes.first()->height());

        // Actual prose between two quotes must not be swallowed into either.
        widget.setMessage(QStringLiteral("> First quote\nPlain text\n> Second quote"));
        showAndSettle(widget, QSize(360, 500));
        QCOMPARE(widget.findChildren<QTextBrowser*>(
                     QStringLiteral("messageQuoteRichText")).size(), 2);
    }

    void shortQuoteHasNoExpandAction()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("> A short quoted line."));
        showAndSettle(widget, QSize(450, 140));
        auto* toggle = widget.findChild<QToolButton*>(
            QStringLiteral("quotedPostShowMore"));
        QVERIFY(toggle);
        QTRY_VERIFY(toggle->isHidden());
    }

    void inlineCodeRequestsInstalledFixedPitchFont()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("Prose and `int value = 42;` code"));
        showAndSettle(widget, QSize(420, 120));
        auto* browser = widget.findChild<QTextBrowser*>(
            QStringLiteral("messageRichText"));
        QVERIFY(browser);
        QTextCursor code = browser->document()->find(
            QStringLiteral("int value = 42;"));
        QVERIFY(!code.isNull());
        // QTextDocument::find returns a selection whose cursor is at its
        // trailing boundary. Inspect inside the code span, not the following
        // prose character's format.
        code.setPosition(code.selectionStart() + 1);
        QCOMPARE(code.charFormat().fontFixedPitch(), true);
        const QString expected = QFontDatabase::systemFont(
            QFontDatabase::FixedFont).family();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QVERIFY(code.charFormat().fontFamilies().toStringList().contains(expected));
#else
        QCOMPARE(code.charFormat().fontFamily(), expected);
#endif
#else
        QSKIP("Markdown code spans need Qt 5.14 or newer");
#endif
    }

    void emojiShortcodesRemainLiteralInMarkdownCode()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        QTextDocument document;
        MessageFormatter::buildMarkdownDocument(document,
            QStringLiteral("Outside :thinking_face: and `:thinking_face:`\n\n```\n:thinking_face:\n```"));
        const QString text = document.toPlainText();
        QCOMPARE(text.count(QStringLiteral(":thinking_face:")), 2);
#else
        QSKIP("Markdown requires Qt 5.14 or newer");
#endif
    }

    void inlineCodeBackgroundFollowsPalette()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        MessageContentWidget widget;
        QPalette custom = widget.palette();
        const QColor firstColor(35, 45, 55);
        custom.setColor(QPalette::Text, firstColor);
        widget.setPalette(custom);
        widget.setMessage(QStringLiteral("Normal `inline()` text"));
        showAndSettle(widget);

        const auto checkCode = [&widget](const QColor& expected) {
            auto* browser = widget.findChild<QTextBrowser*>(
                QStringLiteral("messageRichText"));
            if (!browser) return false;
            QTextCursor code = browser->document()->find(QStringLiteral("inline()"));
            QTextCursor normal = browser->document()->find(QStringLiteral("Normal"));
            if (code.isNull() || normal.isNull()) return false;
            code.setPosition(code.selectionStart() + 1);
            normal.setPosition(normal.selectionStart() + 1);
            QColor wanted = expected;
            wanted.setAlpha(22);
            return code.charFormat().background().color() == wanted
                && normal.charFormat().background().style() == Qt::NoBrush;
        };
        QVERIFY(checkCode(firstColor));

        const QColor nextColor(215, 225, 235);
        custom.setColor(QPalette::Text, nextColor);
        widget.setPalette(custom);
        QTRY_VERIFY(checkCode(nextColor));
#else
        QSKIP("Markdown code spans need Qt 5.14 or newer");
#endif
    }

    void longPlainTokenWrapsAnywhere()
    {
        MessageContentWidget widget;
        widget.setMessage(QString(1000, QLatin1Char('x')));
        showAndSettle(widget);

        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);
        QCOMPARE(richText->document()->defaultTextOption().wrapMode(),
                 QTextOption::WrapAtWordBoundaryOrAnywhere);
        QVERIFY2(renderedLineCount(*richText, 120) > 1,
                 "A long unbroken normal-text token must wrap inside the message");
    }

    void oneLineHeightIsStableAfterOwnerLayoutSettles()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("short message"));
        showAndSettle(widget, QSize(320, 120));

        auto* richText =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);

        // The parent layout owns the child's final width. Once that width has
        // settled, deferred document/layout work must not keep changing the
        // row height on subsequent event-loop turns.
        const int settledHeight = richText->height();
        QVERIFY(settledHeight > 0);
        for (int i = 0; i < 4; ++i) {
            QCoreApplication::processEvents();
        }
        QCOMPARE(richText->height(), settledHeight);
    }

    void wrappedTextReportsSettledHeight()
    {
        MessageContentWidget widget;
        QSignalSpy geometrySpy(&widget, &MessageContentWidget::dimensionsChanged);
        widget.setMessage(QString(1000, QLatin1Char('x')));
        showAndSettle(widget, QSize(120, 200));

        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);
        QVERIFY2(richText->height() > 2 * richText->fontMetrics().height(),
                 "Wrapped text must expand the real message widget height");
        QVERIFY2(geometrySpy.count() > 0,
                 "A settled text reflow must notify the containing post about its new geometry");
    }

    void hoverUnderlinesOnlyThePointedLink()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("[First **part**](https://example.invalid/a) plain "
                                         "[Second](https://example.invalid/a) @user_a ~channel-a #topic"));
        showAndSettle(widget, QSize(640, 120));
        auto* browser = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        UserMentionLinkifier::linkify(*browser->document(), {}, QStringLiteral("team-a"));
        for (const auto& text : {QStringLiteral("First part"), QStringLiteral("Second"),
                                 QStringLiteral("@user_a"), QStringLiteral("~channel-a"),
                                 QStringLiteral("#topic"), QStringLiteral("plain")}) {
            auto cursor = browser->document()->find(text);
            QVERIFY2(!cursor.isNull(), qPrintable(text));
            cursor.setPosition(cursor.selectionStart() + 1);
            QVERIFY(!cursor.charFormat().fontUnderline());
            const auto pos = browser->cursorRect(cursor).center();
            QMouseEvent move(QEvent::MouseMove, pos, browser->viewport()->mapToGlobal(pos),
                             Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(browser->viewport(), &move);
            const auto selections = browser->extraSelections();
            if (text == QStringLiteral("plain")) {
                QVERIFY(selections.isEmpty());
                continue;
            }
            QVERIFY2(selections.size() == 1, qPrintable(text));
            QCOMPARE(selections.first().cursor.selectedText(), text);
            QVERIFY(selections.first().format.fontUnderline());
            QVERIFY(!cursor.charFormat().fontUnderline());
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(browser->viewport(), &leave);
            QVERIFY(browser->extraSelections().isEmpty());
        }
    }

    void draggingExternalLinkRequestsUriDrag()
    {
        MessageContentWidget widget;
        widget.setMessage(
            QStringLiteral("[Example](https://example.com/path?q=1)"));
        showAndSettle(widget, QSize(320, 120));

        auto* richText =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);

        QTextCursor linkCursor =
            richText->document()->find(QStringLiteral("Example"));
        QVERIFY(!linkCursor.isNull());
        linkCursor.setPosition(linkCursor.selectionStart() + 1);
        const QPoint pressPosition =
            richText->cursorRect(linkCursor).center();

        QSignalSpy dragSpy(
            &widget, &MessageContentWidget::linkDragRequested);
        QTest::mousePress(
            richText->viewport(), Qt::LeftButton, Qt::NoModifier,
            pressPosition);

        const QPoint dragPosition =
            pressPosition + QPoint(QApplication::startDragDistance() + 8, 0);
        QMouseEvent moveEvent(
            QEvent::MouseMove,
            dragPosition,
            richText->viewport()->mapToGlobal(dragPosition),
            Qt::NoButton,
            Qt::LeftButton,
            Qt::NoModifier);
        QApplication::sendEvent(richText->viewport(), &moveEvent);

        QCOMPARE(dragSpy.count(), 1);
        QCOMPARE(
            dragSpy.takeFirst().at(0).toString(),
            QStringLiteral("https://example.com/path?q=1"));
    }

    void internalMentionLinkIsNotDraggable()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("[user](mattermost-user://alice)"));
        showAndSettle(widget, QSize(320, 120));

        auto* richText =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);

        QTextCursor linkCursor =
            richText->document()->find(QStringLiteral("user"));
        QVERIFY(!linkCursor.isNull());
        linkCursor.setPosition(linkCursor.selectionStart() + 1);
        const QPoint pressPosition =
            richText->cursorRect(linkCursor).center();

        QSignalSpy dragSpy(
            &widget, &MessageContentWidget::linkDragRequested);
        QTest::mousePress(
            richText->viewport(), Qt::LeftButton, Qt::NoModifier,
            pressPosition);

        const QPoint dragPosition =
            pressPosition + QPoint(QApplication::startDragDistance() + 8, 0);
        QMouseEvent moveEvent(
            QEvent::MouseMove,
            dragPosition,
            richText->viewport()->mapToGlobal(dragPosition),
            Qt::NoButton,
            Qt::LeftButton,
            Qt::NoModifier);
        QApplication::sendEvent(richText->viewport(), &moveEvent);

        QCOMPARE(dragSpy.count(), 0);
    }

    void richTextBackgroundLetsPostHoverShowThrough()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("hover me"));
        showAndSettle(widget);

        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);
        QVERIFY2(!richText->viewport()->autoFillBackground(),
                 "The rich-text viewport must not cover the containing post hover background");
        QVERIFY2(richText->styleSheet().isEmpty(),
                 "Rich text transparency must not rely on a per-widget style sheet");
    }

    void markdownListRemainsStructuralAfterMaterialization()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("- first\n- second"));
        showAndSettle(widget, QSize(480, 120));

        auto* richText =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);

        const QTextBlock first = richText->document()->firstBlock();
        const QTextBlock second = first.next();
        QVERIFY(first.isValid());
        QVERIFY(second.isValid());
        QVERIFY2(first.textList(), qPrintable(richText->document()->toHtml()));
        QVERIFY2(second.textList(), qPrintable(richText->document()->toHtml()));
        QCOMPARE(second.textList(), first.textList());
#else
        QSKIP("Structured Markdown rendering requires Qt 5.14 or newer");
#endif
    }

    void paletteChangeDefersContentRebuild()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("theme-sensitive text"));
        showAndSettle(widget);

        QSignalSpy refreshSpy(&widget, &MessageContentWidget::paletteRefreshCompleted);
        auto* originalBrowser =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(originalBrowser != nullptr);
        QPointer<QTextBrowser> originalBrowserGuard(originalBrowser);

        QPalette firstPalette = widget.palette();
        firstPalette.setColor(QPalette::Text, Qt::red);
        widget.setPalette(firstPalette);
        QPalette secondPalette = firstPalette;
        secondPalette.setColor(QPalette::Text, Qt::blue);
        widget.setPalette(secondPalette);

        QVERIFY2(!originalBrowserGuard.isNull(),
                 "Palette propagation must not synchronously destroy message children");
        QCOMPARE(refreshSpy.count(), 0);

        QTRY_COMPARE(refreshSpy.count(), 1);
        QVERIFY2(originalBrowserGuard.isNull(),
                 "The deferred refresh should replace the old text widget afterwards");
        auto* rebuiltBrowser =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(rebuiltBrowser != nullptr);
        QCOMPARE(rebuiltBrowser->toPlainText(), QStringLiteral("theme-sensitive text"));
    }

    void inheritedTargetFontStillRebuildsRichText()
    {
        auto* fontOption = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        const QString previousFont = fontOption->value().toString();

        QFont smallFont = QApplication::font();
        smallFont.setPointSizeF(10.0);
        fontOption->setValue(smallFont.toString());

        QWidget parent;
        MessageContentWidget widget(&parent);
        widget.setMessage(QStringLiteral(
            "A long line that should visibly require more vertical space "
            "after the chat font grows substantially."));
        parent.resize(360, 200);
        widget.resize(320, 120);
        parent.show();
        showAndSettle(widget);

        auto* beforeBrowser =
            widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(beforeBrowser);
        const qreal beforeSize = beforeBrowser->document()->defaultFont().pointSizeF();

        QSignalSpy geometrySpy(&widget, &MessageContentWidget::dimensionsChanged);
        QFont largeFont = smallFont;
        largeFont.setPointSizeF(20.0);

        // Reproduce the ordering that caused the post-row bug: QWidget font
        // inheritance reaches the message first, then the persistent option
        // notification arrives with the same target font.
        parent.setFont(largeFont);
        QApplication::processEvents();
        fontOption->setValue(largeFont.toString());

        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            auto* browser =
                widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
            return browser
                && browser->document()->defaultFont().pointSizeF() > beforeSize * 1.8;
        })(), 1000);
        QTRY_VERIFY_WITH_TIMEOUT(geometrySpy.count() > 0, 1000);

        fontOption->setValue(previousFont);
    }

    void chatFontChangesMaterializedContentLive()
    {
        auto* fontOption = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        const QString previousFont = fontOption->value().toString();

        QFont firstFont = QApplication::font();
        firstFont.setPointSizeF(10.0);
        firstFont.setItalic(false);
        fontOption->setValue(firstFont.toString());

        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("live font"));
        showAndSettle(widget);

        auto currentFont = [&widget]() {
            auto* browser =
                widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
            return browser ? browser->document()->defaultFont() : QFont();
        };

        QCOMPARE(currentFont().pointSizeF(), 10.0);
        QCOMPARE(currentFont().italic(), false);
        QSignalSpy geometrySpy(&widget, &MessageContentWidget::dimensionsChanged);

        QFont secondFont = firstFont;
        secondFont.setPointSizeF(15.0);
        secondFont.setItalic(true);
        fontOption->setValue(secondFont.toString());

        QTRY_COMPARE(currentFont().pointSizeF(), 15.0);
        QTRY_COMPARE(currentFont().italic(), true);
        QTRY_VERIFY_WITH_TIMEOUT(geometrySpy.count() > 0, 1000);

        fontOption->setValue(previousFont);
    }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void codeFontFamilyChangesMaterializedFences()
    {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
        auto* option = MLOptions::instance()->optionObject<QString>(
            CODE_FONT_FAMILY, QString());
        const QString original = option->value().toString();
        struct Restore {
            MLOptionObject* option;
            QString value;
            ~Restore() { option->setValue(value); }
        } restore { option, original };

        const QString platformFixed = QFontDatabase::systemFont(
            QFontDatabase::FixedFont).family();
        // Use a distinct declared family so the test exercises the full
        // option -> MessageContentWidget -> QPlainTextEdit pipeline.
        const QString overrideFamily = QStringLiteral("MatterLeast Test Mono");
        option->setValue(overrideFamily);
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral(R"(before

```cpp
int i;
```)"));
        widget.resize(480, 240);
        widget.show();

        auto* block = widget.findChild<QPlainTextEdit*>(
            QStringLiteral("messageCodeBlock"));
        QVERIFY(block);
        QCOMPARE(block->font().family(), overrideFamily);
        QCOMPARE(block->document()->defaultFont().family(), overrideFamily);
        const qreal size = block->font().pointSizeF();

        option->setValue(platformFixed);
        QTRY_VERIFY(widget.findChild<QPlainTextEdit*>(
            QStringLiteral("messageCodeBlock"))->font().family() == platformFixed);
        auto* updated = widget.findChild<QPlainTextEdit*>(
            QStringLiteral("messageCodeBlock"));
        QCOMPARE(updated->font().pointSizeF(), size);
#else
        QSKIP("Fenced code blocks require Qt 5.14 or newer");
#endif
    }

    void fencedCodeUsesExplicitChatFontSize()
    {
        auto* option = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        struct Restore {
            MLOptionObject* option;
            QString value;
            ~Restore() { option->setValue(value); }
        } restore { option, option->value().toString() };

        QFont chat = QApplication::font();
        chat.setPointSizeF(9.5);
        option->setValue(chat.toString());
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("Text\n\n```cpp\nint value;\n```"));
        showAndSettle(widget);
        auto* editor = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(editor);
        QCOMPARE(editor->font().pointSizeF(), chat.pointSizeF());
        QCOMPARE(editor->document()->defaultFont().pointSizeF(), chat.pointSizeF());

        chat.setPixelSize(13);
        option->setValue(chat.toString());
        editor = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(editor);
        QCOMPARE(editor->font().pixelSize(), chat.pixelSize());
        QCOMPARE(editor->document()->defaultFont().pixelSize(), chat.pixelSize());
    }

    void markdownHeadingAndCodeScaleWithChatText()
    {
        auto* fontOption = MLOptions::instance()->optionObject<QString>(
            CHAT_FONT, QApplication::font().toString());
        const QString previousFont = fontOption->value().toString();

        QFont smallFont = QApplication::font();
        smallFont.setPointSizeF(10.0);
        fontOption->setValue(smallFont.toString());

        MessageContentWidget widget;
        widget.setMessage(
            QStringLiteral("# Heading\nBody\n\n```cpp\nint answer = 42;\n```"));
        showAndSettle(widget, QSize(320, 260));

        struct Sizes {
            qreal heading = -1.0;
            qreal body = -1.0;
            qreal code = -1.0;
        };

        auto sizes = [&widget]() {
            Sizes result;
            auto* browser =
                widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
            if (browser) {
                QTextDocument* document = browser->document();
                document->documentLayout()->documentSize();

                QTextBlock block = document->begin();
                if (block.isValid()) {
                    result.heading = firstRenderedLineHeight(block);
                    block = block.next();
                }
                while (block.isValid() && block.text().trimmed().isEmpty()) {
                    block = block.next();
                }
                if (block.isValid()) {
                    result.body = firstRenderedLineHeight(block);
                }
            }

            auto* code =
                widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
            if (code) {
                result.code = code->font().pointSizeF();
            }
            return result;
        };

        const Sizes before = sizes();
        QVERIFY(before.heading > before.body);
        QVERIFY(before.body > 0.0);
        QVERIFY(before.code > 0.0);

        QFont largeFont = smallFont;
        largeFont.setPointSizeF(15.0);
        fontOption->setValue(largeFont.toString());
        Sizes after;
        QTRY_VERIFY(([&] {
            after = sizes();
            return after.body > before.body * 1.45
                && after.code > before.code * 1.45;
        })());

        // Qt represents Markdown heading sizes through a relative
        // FontSizeAdjustment rather than an absolute point size. Rendered
        // line-height ratios are font-engine dependent (notably on Fedora /
        // Qt 6.11), so protect the actual contract: the heading must remain
        // larger than body text and must grow when the chat font grows.
        QVERIFY2(after.heading > before.heading,
                 "Markdown heading must grow with the chat text font");
        QVERIFY2(after.heading > after.body,
                 "Markdown heading must remain larger than body text");
        QVERIFY2(after.code < before.code * 1.55,
                 "Fenced code should follow the same chat text scale");

        fontOption->setValue(previousFont);
    }
#endif

    void inlineUnicodeEmojiUsesLargerFont()
    {
        const QString fire = QString::fromUtf8("\xF0\x9F\x94\xA5");

        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("A ") + fire + QStringLiteral(" B"));
        showAndSettle(widget);

        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);

        const QString plainText = richText->document()->toPlainText();
        const int emojiPosition = plainText.indexOf(fire);
        QVERIFY(emojiPosition >= 0);

        QTextCursor textCursor(richText->document());
        textCursor.setPosition(1);
        qreal textSize = textCursor.charFormat().fontPointSize();
        if (textSize <= 0.0) {
            textSize = richText->document()->defaultFont().pointSizeF();
        }

        const qreal emojiSize = emojiPointSize(*richText, fire);

        QVERIFY(textSize > 0.0);
        QVERIFY2(emojiSize > textSize * 1.25 && emojiSize < textSize * 1.35,
                 "Inline Unicode emoji should render at approximately 1.3x the surrounding text size");
    }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void emojiToolTipsSurviveMessageRendering()
    {
        const QString fire = QString::fromUtf8("\xF0\x9F\x94\xA5");
        const QString custom = QStringLiteral("mattermost_qt_tooltip_test");
        EmojiRegistry registry;
        registry.addCustomEmoji(custom, QStringLiteral("/nonexistent/emoji-tooltip.png"));
        MessageContentWidget widget;
        widget.setEmojiRegistry(&registry);
        widget.setMessage(QStringLiteral("A :+1: ") + fire + QStringLiteral(" :")
                          + custom + QStringLiteral(": [link](https://example.com) Z"));
        showAndSettle(widget);
        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);
        const QString plain = richText->document()->toPlainText();
        const auto tip = [richText, &plain](const QString& text) {
            const int pos = plain.indexOf(text);
            if (pos < 0)
                return QString();
            QTextCursor cursor(richText->document());
            cursor.setPosition(pos + text.size());
            return cursor.charFormat().toolTip();
        };
        const QString thumb = QString::fromUtf8("\xF0\x9F\x91\x8D");
        QCOMPARE(tip(thumb), QStringLiteral(":+1:"));
        QCOMPARE(tip(fire), QStringLiteral(":fire:"));
        QCOMPARE(firstImageFormat(*richText).toolTip(), QStringLiteral(":%1:").arg(custom));
        QCOMPARE(tip(QStringLiteral("link")), QStringLiteral("https://example.com"));
        QVERIFY(tip(QStringLiteral("Z")).isEmpty());
    }
#endif

    void inlineCustomEmojiUsesFontRelativeSizeAndMiddleAlignment()
    {
        const QString name = QStringLiteral("mattermost_qt_inline_custom_test");
        EmojiRegistry registry;
        registry.addCustomEmoji(
            name,
            QStringLiteral("/nonexistent/mattermost-qt-inline-test.png"));

        MessageContentWidget widget;
        widget.setEmojiRegistry(&registry);
        widget.setMessage(QStringLiteral("A :") + name + QStringLiteral(": B"));
        showAndSettle(widget);

        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);

        const QTextImageFormat imageFormat = firstImageFormat(*richText);
        QVERIFY(imageFormat.isValid());
        const int expected = qRound(
            QFontMetrics(richText->document()->defaultFont()).ascent() * 1.3);
        QVERIFY2(std::abs(imageFormat.height() - expected) <= 1.0,
                 qPrintable(QStringLiteral("inline custom emoji height %1, expected %2")
                     .arg(imageFormat.height()).arg(expected)));
        QCOMPARE(imageFormat.verticalAlignment(), QTextCharFormat::AlignMiddle);
    }

    void emojiOnlyUnicodeUsesJumboFont()
    {
        const QString fire = QString::fromUtf8("\xF0\x9F\x94\xA5");

        MessageContentWidget inlineWidget;
        inlineWidget.setMessage(QStringLiteral("A ") + fire + QStringLiteral(" B"));
        showAndSettle(inlineWidget);
        auto* inlineText = inlineWidget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(inlineText != nullptr);

        MessageContentWidget jumboWidget;
        jumboWidget.setMessage(QStringLiteral("  ") + fire + QStringLiteral("  "));
        showAndSettle(jumboWidget);
        auto* jumboText = jumboWidget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(jumboText != nullptr);

        const qreal inlineSize = emojiPointSize(*inlineText, fire);
        const qreal jumboSize = emojiPointSize(*jumboText, fire);
        QVERIFY(inlineSize > 0.0);
        QVERIFY2(jumboSize > inlineSize * 2.8,
                 "An emoji-only message should render its Unicode emoji at roughly 4em");
    }

    void emojiOnlyCustomEmojiUsesJumboImage()
    {
        const QString name = QStringLiteral("mattermost_qt_jumbo_test");
        EmojiRegistry registry;
        registry.addCustomEmoji(
            name,
            QStringLiteral("/nonexistent/mattermost-qt-jumbo-test.png"));

        MessageContentWidget inlineWidget;
        inlineWidget.setEmojiRegistry(&registry);
        inlineWidget.setMessage(QStringLiteral("A :") + name + QStringLiteral(": B"));
        showAndSettle(inlineWidget);
        auto* inlineText = inlineWidget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(inlineText != nullptr);

        MessageContentWidget jumboWidget;
        jumboWidget.setEmojiRegistry(&registry);
        jumboWidget.setMessage(QStringLiteral("  :") + name + QStringLiteral(":  "));
        showAndSettle(jumboWidget);
        auto* jumboText = jumboWidget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(jumboText != nullptr);

        const qreal inlineWidth = firstImageWidth(*inlineText);
        const QTextImageFormat jumboFormat = firstImageFormat(*jumboText);
        QVERIFY(inlineWidth > 0.0);
        QVERIFY2(jumboFormat.width() > inlineWidth * 2.8,
                 "An emoji-only custom emoji should render at roughly 4em too");
        QCOMPARE(jumboFormat.verticalAlignment(), QTextCharFormat::AlignMiddle);
    }

    void animatedEmojiRepaintsOnlyItsFrame_data()
    {
        QTest::addColumn<bool>("transparent");
        QTest::addColumn<int>("count");
        QTest::newRow("opaque") << false << 1;
        QTest::newRow("many-opaque") << false << 24;
        QTest::newRow("transparent") << true << 1;
    }

    void animatedEmojiRepaintsOnlyItsFrame()
    {
        QFETCH(bool, transparent);
        QFETCH(int, count);
        if (!QMovie::supportedFormats().contains("gif"))
            QSKIP("Qt GIF image plugin unavailable");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(QStringLiteral("animated.gif"));
        QVERIFY(AnimatedEmojiFixture::write(path, transparent));
        EmojiRegistry registry;
        registry.addCustomEmoji(QStringLiteral("animated_test"), path);

        QWidget clip;
        clip.resize(420, 200);
        MessageContentWidget widget(&clip);
        widget.setEmojiRegistry(&registry);
        const QColor background(248, 223, 151);
        QPalette palette = widget.palette();
        palette.setColor(QPalette::Window, background);
        widget.setPalette(palette);
        widget.setAutoFillBackground(true);
        widget.setMessage(QStringLiteral("Some words before the emoji in a line that can wrap %1after\n\nAnother line")
                              .arg(QStringLiteral(":animated_test: ").repeated(count)));
        clip.show();
        showAndSettle(widget, QSize(420, 200));
        auto* browser = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(browser);
        auto& scheduler = ITEAnimationScheduler::instance();
        QTRY_COMPARE(scheduler.subscriptionCount(), count);
        QCOMPARE(scheduler.activeAnimationCount(), 1);
        QCOMPARE(scheduler.cachedPixmapCount(), 1);
        const auto frameWidgets = [browser] {
            return browser->viewport()->findChildren<QWidget*>(QStringLiteral("animatedEmojiFrame"));
        };
        QTRY_COMPARE(frameWidgets().size(), transparent ? 0 : count);
        QTest::qWait(100);
        class PaintProbe final : public QObject {
        public:
            QVector<QRect> regions;
            bool eventFilter(QObject*, QEvent* event) override
            {
                if (event->type() == QEvent::Paint)
                    regions.append(static_cast<QPaintEvent*>(event)->region().boundingRect());
                return false;
            }
        } viewportProbe, frameProbe;
        browser->viewport()->installEventFilter(&viewportProbe);
        if (!transparent) {
            auto* frame = frameWidgets().constFirst();
            QVERIFY(frame->testAttribute(Qt::WA_OpaquePaintEvent));
            QVERIFY(frame->testAttribute(Qt::WA_TransparentForMouseEvents));
            QVERIFY(!browser->viewport()->childAt(frame->geometry().center()));
            frame->installEventFilter(&frameProbe);
        }
        QSignalSpy contents(browser->document(), &QTextDocument::contentsChanged);
        QSignalSpy sizes(browser->document()->documentLayout(),
                         &QAbstractTextDocumentLayout::documentSizeChanged);
        const auto before = browser->document()->size();
        if (transparent) {
            QTRY_VERIFY_WITH_TIMEOUT(viewportProbe.regions.size() >= 2, 2500);
            for (const auto& rect : viewportProbe.regions)
                QVERIFY(rect.width() <= 64 && rect.height() <= 64);
        } else {
            QTRY_VERIFY_WITH_TIMEOUT(frameProbe.regions.size() >= 2, 2500);
            QVERIFY(viewportProbe.regions.isEmpty());
        }
        QCOMPARE(contents.size(), 0);
        QCOMPARE(sizes.size(), 0);
        QCOMPARE(browser->document()->size(), before);
        browser->viewport()->removeEventFilter(&viewportProbe);
        if (transparent) {
            const QRect damage = viewportProbe.regions.constFirst();
            const auto pixels = widget.grab(QRect(browser->viewport()->mapTo(&widget, damage.topLeft()),
                                                  damage.size())).toImage();
            bool hasBackground = false;
            for (int y = 0; y < pixels.height(); ++y) {
                for (int x = 0; x < pixels.width(); ++x)
                    hasBackground |= pixels.pixelColor(x, y) == background;
            }
            QVERIFY(hasBackground);
            const auto center = pixels.pixelColor(pixels.width() / 2, pixels.height() / 2);
            QVERIFY(center == QColor(Qt::red) || center == QColor(0, 100, 220));
        } else if (count == 1) {
            const auto pixels = frameWidgets().constFirst()->grab().toImage();
            const auto center = pixels.pixelColor(pixels.width() / 2, pixels.height() / 2);
            QVERIFY(center == QColor(Qt::red) || center == QColor(0, 128, 0));
            const QPoint widePosition = frameWidgets().constFirst()->pos();
            widget.resize(190, 200);
            QTRY_VERIFY(frameWidgets().size() == 1 && frameWidgets().constFirst()->pos() != widePosition);
            QCOMPARE(scheduler.subscriptionCount(), 1);

            browser->selectAll();
            QTRY_VERIFY(frameWidgets().isEmpty());
            QCOMPARE(scheduler.subscriptionCount(), 1);
            browser->setTextCursor(QTextCursor(browser->document()));
            QTRY_COMPARE(frameWidgets().size(), 1);

            widget.move(0, -widget.height());
            QVERIFY(widget.isVisible());
            QTRY_COMPARE(scheduler.subscriptionCount(), 0);
            QVERIFY(frameWidgets().isEmpty());
            widget.move(0, 0);
            QTRY_COMPARE(scheduler.subscriptionCount(), 1);
            QTRY_COMPARE(frameWidgets().size(), 1);
        }
        widget.hide();
        QTRY_COMPARE(scheduler.subscriptionCount(), 0);
        QCOMPARE(scheduler.activeAnimationCount(), 0);
        QCOMPARE(scheduler.cachedPixmapCount(), 0);
        QVERIFY(frameWidgets().isEmpty());
    }

    void jumboCustomEmojiDoesNotUpscalePastNativeBitmap()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("small-custom.png"));
        QImage image(18, 12, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QVERIFY(image.save(path));

        const QString name = QStringLiteral("mattermost_qt_native_cap_test");
        EmojiRegistry registry;
        registry.addCustomEmoji(name, path);

        MessageContentWidget widget;
        widget.setEmojiRegistry(&registry);
        widget.setMessage(QLatin1Char(':') + name + QLatin1Char(':'));
        showAndSettle(widget);

        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);
        const QTextImageFormat imageFormat = firstImageFormat(*richText);
        QCOMPARE(qRound(imageFormat.width()), 18);
        QCOMPARE(qRound(imageFormat.height()), 12);
    }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    void longInlineCodeWrapsAnywhere()
    {
        MessageContentWidget widget;
        const QString token(1000, QLatin1Char('a'));
        widget.setMessage(QLatin1Char('`') + token + QLatin1Char('`'));
        showAndSettle(widget);

        QVERIFY(widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock")) == nullptr);
        auto* richText = widget.findChild<QTextBrowser*>(QStringLiteral("messageRichText"));
        QVERIFY(richText != nullptr);
        QCOMPARE(richText->document()->defaultTextOption().wrapMode(),
                 QTextOption::WrapAtWordBoundaryOrAnywhere);
        QVERIFY2(renderedLineCount(*richText, 120) > 1,
                 "Inline code must wrap instead of widening the whole chat window");
    }

    void fencedCodeGetsOwnHorizontalScrollArea()
    {
        MessageContentWidget widget;
        const QString longLine = QStringLiteral("const char *value = \"")
            + QString(1000, QLatin1Char('x')) + QStringLiteral("\";");
        widget.setMessage(QStringLiteral("```cpp\n") + longLine + QStringLiteral("\n```"));
        showAndSettle(widget, QSize(220, 200));

        auto* codeBlock = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(codeBlock != nullptr);
        QCOMPARE(codeBlock->lineWrapMode(), QPlainTextEdit::NoWrap);
        QCOMPARE(codeBlock->horizontalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
        QCOMPARE(codeBlock->property("codeLanguage").toString(), QStringLiteral("cpp"));
        QCOMPARE(codeBlock->property("sourceHighliteLanguage").toInt(),
                 static_cast<int>(QSourceHighlite::QSourceHighliter::CodeCpp));

        codeBlock->resize(180, codeBlock->height());
        QCoreApplication::processEvents();
        QVERIFY2(codeBlock->horizontalScrollBar()->maximum() > 0,
                 "A long code line must scroll inside its own code block");
        QVERIFY2(widget.minimumSizeHint().width() < 180,
                 "Code content must not impose its unwrapped width on the parent message");
    }

    void multilineCodeKeepsAllLinesVisibleAboveScrollbar()
    {
        MessageContentWidget widget;
        const QString longLine(800, QLatin1Char('x'));
        widget.setMessage(QStringLiteral("```cpp\nline one\n") + longLine
                          + QStringLiteral("\nline three\nline four\nline five\n```"));
        showAndSettle(widget, QSize(220, 300));

        auto* codeBlock = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(codeBlock != nullptr);
        codeBlock->resize(180, codeBlock->height());
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();

        QCOMPARE(codeBlock->document()->blockCount(), 5);
        QVERIFY2(codeBlock->horizontalScrollBar()->maximum() > 0,
                 "The long code line must produce a local horizontal scrollbar");
        const int textHeight = codeBlock->document()->blockCount()
            * codeBlock->fontMetrics().lineSpacing();
        QVERIFY2(codeBlock->viewport()->height() >= textHeight,
                 "The code viewport must be tall enough to show every code line, not only the scrollbar");
    }

    void fencedJsonSelectsJsonHighlighter()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("```json\n{\"answer\": 42}\n```"));
        showAndSettle(widget);

        auto* codeBlock = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(codeBlock != nullptr);
        QCOMPARE(codeBlock->property("sourceHighliteLanguage").toInt(),
                 static_cast<int>(QSourceHighlite::QSourceHighliter::CodeJSON));
    }

    void unknownLanguageStillGetsCodeWidget()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("```made-up-language\nabcdef\n```"));
        showAndSettle(widget);

        auto* codeBlock = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(codeBlock != nullptr);
        QCOMPARE(codeBlock->property("codeLanguage").toString(), QStringLiteral("made-up-language"));
        QVERIFY(!codeBlock->property("sourceHighliteLanguage").isValid());
    }

    void promotedMultilineBackticksUseCodeWidget()
    {
        MessageContentWidget widget;
        widget.setMessage(QStringLiteral("`first line\nsecond line\nthird line`"));
        showAndSettle(widget);

        auto* codeBlock = widget.findChild<QPlainTextEdit*>(QStringLiteral("messageCodeBlock"));
        QVERIFY(codeBlock != nullptr);
        QCOMPARE(codeBlock->toPlainText(), QStringLiteral("first line\nsecond line\nthird line"));
    }
#endif
};

QTEST_MAIN(MessageContentWidgetTest)

#include "MessageContentWidgetTest.moc"
