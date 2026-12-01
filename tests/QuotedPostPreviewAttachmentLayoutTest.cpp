#include <QtTest>

#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QLayout>
#include <QToolButton>
#include <QWheelEvent>

#include "backend/AttachmentService.h"
#include "backend/types/BackendFile.h"
#include "chat-area/QuotedPostPreview.h"
#include "chat-area/post/attachments/AttachedBinaryFile.h"
#include "chat-area/post/attachments/PostAttachmentList.h"

using namespace Mattermost;

class QuotedPostPreviewAttachmentLayoutTest final : public QObject
{
    Q_OBJECT

private slots:
    void longQuoteCanExpandAndCollapseWithoutNavigating()
    {
        QuotedPostPreview preview(nullptr, 2);
        QStringList paragraphs;
        for (int i = 0; i < 16; ++i) {
            paragraphs << QStringLiteral("Original paragraph %1 with enough words to wrap.").arg(i);
        }
        preview.setPreview(QStringLiteral("Replying to Author"),
                           paragraphs.join(QLatin1Char('\n')));
        preview.resize(400, 80);
        preview.show();

        auto* browser = preview.findChild<QTextBrowser*>(
            QStringLiteral("quotedPostExcerpt"));
        auto* toggle = preview.findChild<QToolButton*>(
            QStringLiteral("quotedPostShowMore"));
        QVERIFY(browser);
        QVERIFY(toggle);
        // The text-only action follows the palette's link role, including
        // when the desktop switches between light and dark palettes.
        QPalette linkPalette = preview.palette();
        linkPalette.setColor(QPalette::Link, QColor(QStringLiteral("#275fba")));
        preview.setPalette(linkPalette);
        QCOMPARE(toggle->palette().color(QPalette::Link),
                 linkPalette.color(QPalette::Link));
        linkPalette.setColor(QPalette::Link, QColor(QStringLiteral("#93d1fb")));
        preview.setPalette(linkPalette);
        QCOMPARE(toggle->palette().color(QPalette::Link),
                 linkPalette.color(QPalette::Link));
        QTRY_VERIFY(!toggle->isHidden());
        const int collapsedHeight = browser->height();
        QVERIFY(collapsedHeight > 0);
        QCOMPARE(toggle->text(), QuotedPostPreview::tr("Show more…"));

        int navigations = 0;
        preview.setActivatedCallback([&navigations] { ++navigations; });
        QSignalSpy dimensions(&preview, &QuotedPostPreview::dimensionsChanged);
        QTest::mouseClick(toggle, Qt::LeftButton);
        QTRY_VERIFY(browser->height() > collapsedHeight);
        QCOMPARE(toggle->text(), QuotedPostPreview::tr("Show less"));
        QVERIFY(dimensions.count() > 0);
        QCOMPARE(navigations, 0);
        QVERIFY(browser->toPlainText().contains(QStringLiteral("Original paragraph 15")));

        // An ordinary content refresh must not revoke explicit expansion.
        preview.setPreview(QStringLiteral("Replying to Author"),
                           paragraphs.join(QLatin1Char('\n')));
        QTRY_VERIFY(browser->height() > collapsedHeight);
        QCOMPARE(toggle->text(), QuotedPostPreview::tr("Show less"));

        // The expanded quote grows the containing row; it must not create
        // a second scrolling surface inside the chat timeline.
        QCOMPARE(browser->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QCOMPARE(browser->verticalScrollBar()->value(), 0);

        dimensions.clear();
        QTest::mouseClick(toggle, Qt::LeftButton);
        QTRY_COMPARE(browser->height(), collapsedHeight);
        QCOMPARE(toggle->text(), QuotedPostPreview::tr("Show more…"));
        QVERIFY(dimensions.count() > 0);
        QCOMPARE(navigations, 0);

        // Ordinary quote clicks continue to navigate to the original.
        QTest::mouseClick(browser->viewport(), Qt::LeftButton);
        QCOMPARE(navigations, 1);
    }

    void shortQuoteNeedsNoShowMoreAndReflowsWithWidth()
    {
        QuotedPostPreview preview(nullptr, 2);
        preview.setPreview(QStringLiteral("Replying to Author"),
                           QStringLiteral("A short quoted reply."));
        preview.resize(480, 80);
        preview.show();
        auto* toggle = preview.findChild<QToolButton*>(
            QStringLiteral("quotedPostShowMore"));
        auto* browser = preview.findChild<QTextBrowser*>(
            QStringLiteral("quotedPostExcerpt"));
        QVERIFY(toggle);
        QVERIFY(browser);
        QCOMPARE(browser->lineWrapMode(), QTextEdit::FixedPixelWidth);
        QTRY_VERIFY(toggle->isHidden());

        // The decision depends on rendered lines, not character count.
        preview.setPreview(QStringLiteral("Replying to Author"),
            QStringLiteral("A quoted message with enough words to wrap across "
                           "several lines in a narrow conversation, but whose "
                           "entire text fits into a single wide line."));
        preview.resize(1200, 100);
        QTRY_VERIFY(toggle->isHidden());
        // QTextEdit's own resize handler must not reset the document width
        // behind the quote preview's back (regression on Qt 5).
        QCOMPARE(browser->document()->pageSize().width(),
                 qreal(browser->lineWrapColumnOrWidth()));
        preview.resize(220, 100);
        QTRY_VERIFY(!toggle->isHidden());
        QCOMPARE(browser->document()->pageSize().width(),
                 qreal(browser->lineWrapColumnOrWidth()));
        preview.resize(1200, 100);
        const auto geometryState = [&] {
            QTextDocument probe;
            probe.setHtml(browser->document()->toHtml());
            probe.setDefaultFont(browser->document()->defaultFont());
            probe.setDocumentMargin(browser->document()->documentMargin());
            const int contentWidth = preview.width()
                - preview.layout()->contentsMargins().left()
                - preview.layout()->contentsMargins().right()
                - 3 - preview.layout()->spacing();
            probe.setTextWidth(qMax(1, contentWidth));
            return QStringLiteral("preview=%1 browser=%2 viewport=%3 wrap=%4 "
                                  "page=%5 displayHeight=%6 measuredAtWidth=%7 "
                                  "lineSpacing=%8 toggleHidden=%9")
                .arg(preview.width()).arg(browser->width())
                .arg(browser->viewport()->width())
                .arg(browser->lineWrapColumnOrWidth())
                .arg(browser->document()->pageSize().width())
                .arg(browser->document()->size().height())
                .arg(probe.size().height())
                .arg(browser->fontMetrics().lineSpacing())
                .arg(toggle->isHidden());
        };
        QTRY_VERIFY2(toggle->isHidden(), qPrintable(geometryState()));
        QCOMPARE(browser->document()->pageSize().width(),
                 qreal(browser->lineWrapColumnOrWidth()));
    }

    void permalinkExcerptDoesNotScrollInternally()
    {
        QuotedPostPreview preview(nullptr, 4);
        QStringList paragraphs;
        for (int i = 0; i < 25; ++i) {
            paragraphs.push_back(QStringLiteral("Paragraph %1: quoted permalink content").arg(i));
        }
        preview.setPreview(QStringLiteral("Sender · Channel"),
                           paragraphs.join(QString(QChar::LineFeed).repeated(2)));
        preview.resize(460, 150);
        preview.show();

        auto* browser = preview.findChild<QTextBrowser*>(
            QStringLiteral("quotedPostExcerpt"));
        QVERIFY(browser);
        QScrollBar* scrollbar = browser->verticalScrollBar();
        QVERIFY(scrollbar);

        // The document remains full-size for formatting/link interaction,
        // but a four-line excerpt must always display its first lines.
        QTRY_VERIFY(scrollbar->maximum() > 0);
        QCOMPARE(scrollbar->value(), 0);
        scrollbar->setValue(scrollbar->maximum());
        QCOMPARE(scrollbar->value(), 0);

        const QPoint local = browser->viewport()->rect().center();
        const QPoint global = browser->viewport()->mapToGlobal(local);
        QWheelEvent wheel(QPointF(local), QPointF(global), QPoint(),
                          QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(browser->viewport(), &wheel);
        QCOMPARE(scrollbar->value(), 0);
        QVERIFY2(!wheel.isAccepted(),
                 "The excerpt must not steal wheel events from the chat timeline");
    }

    void permalinkBinaryFileUsesPreviewWidth()
    {
        AttachmentService service;
        QuotedPostPreview preview(nullptr, 4);
        preview.setPreview(
            QStringLiteral("Sergey · Extended Platform Chat"),
            QStringLiteral("Could someone help with the server logs?"),
            true);
        const BackendFile file(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("file00000000000000000000001")},
            {QStringLiteral("name"), QStringLiteral("test_hw.tar")},
            {QStringLiteral("mime_type"), QStringLiteral("application/x-compressed-tar")},
            {QStringLiteral("size"), 230932},
        });
        preview.setInteractiveAttachments(
            service, std::list<BackendFile> {file}, QStringLiteral("Sergey"));
        preview.resize(650, 300);
        preview.show();

        auto* list = preview.findChild<PostAttachmentList*>();
        auto* innerList = list ? list->findChild<QListWidget*>() : nullptr;
        auto* card = preview.findChild<AttachedBinaryFile*>();
        QVERIFY(list);
        QVERIFY(innerList);
        QVERIFY(card);
        // A permalink card's attachment list must also let wheel scrolling
        // reach the outer timeline while preserving clickable file controls.
        const QPoint wheelPos = innerList->viewport()->rect().center();
        const QPoint wheelGlobal = innerList->viewport()->mapToGlobal(wheelPos);
        QWheelEvent fileWheel(QPointF(wheelPos), QPointF(wheelGlobal), QPoint(),
                              QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(innerList->viewport(), &fileWheel);
        QVERIFY2(!fileWheel.isAccepted(),
                 "Attachment cards in a permalink preview must not steal wheel events");
        auto* metadata = card->findChild<QLabel*>(QStringLiteral("metadataLabel"));
        auto* download = card->findChild<QPushButton*>(
            QStringLiteral("downloadButton"));
        auto* open = card->findChild<QPushButton*>(QStringLiteral("openButton"));
        QVERIFY(metadata);
        QVERIFY(download);
        QVERIFY(open);

        QTRY_VERIFY_WITH_TIMEOUT(list->width() >= 500, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(metadata->width() >= 260, 2000);
        // Qt 5 and Qt 6 may assign different heights to QListWidget's
        // containing item widget. What matters for the original regression
        // is the width-dependent wrapping of the metadata itself, not the
        // outer card's total allocated height.
        const int metadataTextHeight = metadata->heightForWidth(metadata->width());
        QVERIFY2(metadataTextHeight > 0
                     && metadataTextHeight <= 6 * metadata->fontMetrics().lineSpacing(),
                 qPrintable(QStringLiteral("Metadata wraps too deeply: width=%1 textHeight=%2")
                                .arg(metadata->width()).arg(metadataTextHeight)));
        QVERIFY2(download->geometry().right() < open->geometry().left()
                     || download->mapToGlobal(download->rect().topRight()).x()
                            < open->mapToGlobal(open->rect().topLeft()).x(),
                 "Download and open buttons must not overlap");
        QVERIFY(list->rect().contains(list->mapFromGlobal(
            open->mapToGlobal(open->rect().center()))));

        // Resizing the containing chat must not return the file to its
        // initial narrow intrinsic list size.
        preview.resize(460, 300);
        QTRY_VERIFY_WITH_TIMEOUT(list->width() >= 350, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(metadata->width() >= 170, 2000);
        const int resizedTextHeight = metadata->heightForWidth(metadata->width());
        QVERIFY2(resizedTextHeight > 0
                     && resizedTextHeight <= 7 * metadata->fontMetrics().lineSpacing(),
                 qPrintable(QStringLiteral("Metadata wraps too deeply after resize: width=%1 textHeight=%2")
                                .arg(metadata->width()).arg(resizedTextHeight)));
    }
};

QTEST_MAIN(QuotedPostPreviewAttachmentLayoutTest)
#include "QuotedPostPreviewAttachmentLayoutTest.moc"
