#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWidget>
#include <QtTest>

#include "chat-area/FormattingToolbarOverlay.h"
#include "ui/FlowLayout.h"

using namespace Mattermost;

class FormattingToolbarOverlayTest : public QObject
{
    Q_OBJECT

private slots:
    void attachmentsAndEarlyMultilineGrowthDoNotOverlapToolbar()
    {
        // Match ChatArea.ui: a footer layout below the log, containing an
        // attachment row (added dynamically) and a horizontal composer row.
        QWidget host;
        host.resize(520, 480);
        auto* root = new QVBoxLayout(&host);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        auto* log = new QWidget(&host);
        log->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        root->addWidget(log, 1);

        auto* footer = new QVBoxLayout;
        footer->setContentsMargins(0, 0, 0, 0);
        footer->setSpacing(0);
        root->addLayout(footer);

        auto* row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        footer->addLayout(row);

        auto* attachButton = new QPushButton(&host);
        attachButton->setFixedSize(30, 30);
        row->addWidget(attachButton, 0, Qt::AlignBottom);
        auto* editorContainer = new QWidget(&host);
        auto* input = new QVBoxLayout(editorContainer);
        input->setContentsMargins(0, 0, 0, 0);
        input->setSpacing(0);
        auto* toolbar = new QWidget(editorContainer);
        toolbar->setObjectName(QStringLiteral("formattingToolbar"));
        auto* flow = new FlowLayout(toolbar, 0, 1);
        for (int i = 0; i < 8; ++i) {
            auto* button = new QPushButton(QString::number(i), toolbar);
            button->setFixedSize(35, 26);
            flow->addWidget(button);
        }
        input->addWidget(toolbar);
        auto* editor = new QWidget(editorContainer);
        editor->setFixedHeight(20);
        input->addWidget(editor);
        row->addWidget(editorContainer, 1);
        auto* sendButton = new QPushButton(&host);
        sendButton->setFixedSize(30, 30);
        row->addWidget(sendButton, 0, Qt::AlignBottom);

        FormattingToolbarOverlay overlay(host, *editor, *toolbar, *footer);
        host.show();
        QApplication::processEvents();
        overlay.setExpanded(true);
        QEvent enterEditor(QEvent::Enter);
        QApplication::sendEvent(editor, &enterEditor);
        QTest::qWait(150);
        QVERIFY(overlay.panel()->isVisible());

        const auto assertAnchored = [&] {
            // QRect::bottom() is inclusive: the two surfaces touch.
            QTRY_COMPARE(overlay.panel()->geometry().bottom() + 1,
                         footer->geometry().top());
            QVERIFY(overlay.panel()->geometry().bottom()
                    < editor->mapTo(&host, QPoint()).y());
        };
        assertAnchored();

        // Early lines still fit inside the 30 px high button row. The
        // toolbar must not overlap them or wait for arbitrary line counts.
        for (int height : {24, 28, 31, 45, 64}) {
            editor->setFixedHeight(height);
            QApplication::processEvents();
            assertAnchored();
        }

        auto* attachments = new QFrame(&host);
        attachments->setObjectName(QStringLiteral("filesToAttach"));
        attachments->setFixedHeight(68);
        footer->insertWidget(0, attachments);
        QApplication::processEvents();
        assertAnchored();
        QVERIFY(overlay.panel()->geometry().bottom()
                < attachments->mapTo(&host, QPoint()).y());

        // Adding/removing files changes footer height without changing the
        // ChatArea widget size: the overlay must follow these LayoutRequests.
        attachments->setFixedHeight(116);
        QApplication::processEvents();
        assertAnchored();
        footer->removeWidget(attachments);
        delete attachments;
        QApplication::processEvents();
        assertAnchored();
    }

    void pinnedPanelReservesSpaceUntilExplicitlyHidden()
    {
        QWidget host;
        host.resize(520, 480);
        auto* root = new QVBoxLayout(&host);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        auto* log = new QWidget(&host);
        root->addWidget(log, 1);
        auto* dock = new QVBoxLayout;
        dock->setSpacing(0);
        root->addLayout(dock);
        auto* footer = new QVBoxLayout;
        footer->setSpacing(0);
        dock->addLayout(footer);
        auto* toolbar = new QWidget(&host);
        auto* controls = new QHBoxLayout(toolbar);
        controls->setContentsMargins(0, 0, 0, 0);
        auto* action = new QPushButton(toolbar);
        action->setFixedSize(30, 30);
        controls->addWidget(action);
        footer->addWidget(toolbar);
        auto* editor = new QWidget(&host);
        editor->setFixedHeight(40);
        footer->addWidget(editor);
        FormattingToolbarOverlay overlay(host, *editor, *toolbar, *footer);
        auto* pin = new QPushButton(overlay.panel());
        pin->setFixedSize(30, 30);
        overlay.installPin(*pin, *dock);

        host.show();
        QApplication::processEvents();
        const int originalHeight = log->height();
        overlay.setPreferredVisible(true);
        overlay.setPinned(true);
        QTRY_VERIFY(overlay.panel()->isVisible());
        QTRY_COMPARE(log->height(), originalHeight - overlay.panel()->height());
        QTRY_COMPARE(overlay.panel()->geometry().bottom() + 1, footer->geometry().top());

        // Focus loss and native-window leave cannot hide a pinned panel.
        overlay.setExpanded(false);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&host, &leave);
        QTest::qWait(200);
        QVERIFY(overlay.panel()->isVisible());

        // The same preference changed by Ctrl+Down/Up controls visibility,
        // not placement, even if the editor does not currently have focus.
        overlay.setPreferredVisible(false);
        QTRY_VERIFY(overlay.panel()->isHidden());
        QTRY_COMPARE(log->height(), originalHeight);
        overlay.setPreferredVisible(true);
        QTRY_VERIFY(overlay.panel()->isVisible());
        QTRY_COMPARE(log->height(), originalHeight - overlay.panel()->height());

        auto* attachments = new QWidget(&host);
        attachments->setFixedHeight(50);
        footer->insertWidget(0, attachments);
        QTRY_COMPARE(overlay.panel()->geometry().bottom() + 1, attachments->y());
        overlay.setPinned(false);
        QTRY_VERIFY(overlay.panel()->isHidden());
        QTRY_COMPARE(log->height(), originalHeight - attachments->height());
        overlay.setExpanded(true);
        QEvent enter(QEvent::Enter);
        QApplication::sendEvent(editor, &enter);
        QTRY_VERIFY(overlay.panel()->isVisible());
        QTRY_COMPARE(log->height(), originalHeight - attachments->height());
    }

    void previewExpandsUpwardAndTracksGrowingEditor()
    {
        QWidget host;
        host.resize(480, 440);
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* log = new QWidget(&host);
        log->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        layout->addWidget(log, 1);
        auto* footer = new QWidget(&host);
        auto* footerLayout = new QVBoxLayout(footer);
        footerLayout->setContentsMargins(12, 0, 12, 0);
        auto* toolbar = new QWidget(footer);
        toolbar->setObjectName(QStringLiteral("formattingToolbar"));
        auto* flow = new FlowLayout(toolbar, 0, 1);
        for (int i = 0; i < 8; ++i) {
            auto* button = new QPushButton(QString::number(i), toolbar);
            button->setFixedSize(35, 26);
            flow->addWidget(button);
        }
        footerLayout->addWidget(toolbar);
        auto* editor = new QWidget(footer);
        editor->setFixedHeight(36);
        footerLayout->addWidget(editor);
        layout->addWidget(footer);

        FormattingToolbarOverlay overlay(host, *editor, *toolbar,
                                         *footerLayout);
        auto* preview = new QScrollArea(overlay.panel());
        preview->setFrameShape(QFrame::NoFrame);
        preview->setWidgetResizable(true);
        auto* previewBody = new QWidget;
        auto* previewLayout = new QVBoxLayout(previewBody);
        previewLayout->setContentsMargins(0, 0, 0, 0);
        auto* previewText = new QWidget(previewBody);
        previewText->setFixedHeight(28);
        previewLayout->addWidget(previewText);
        preview->setWidget(previewBody);
        auto* eye = new QPushButton(overlay.panel());
        eye->setFixedSize(30, 30);
        overlay.installPreview(*preview, *eye);
        host.show();
        QApplication::processEvents();
        const int logHeight = log->height();
        overlay.setExpanded(true);
        QEvent enterEditor(QEvent::Enter);
        QApplication::sendEvent(editor, &enterEditor);
        QTest::qWait(150);
        QVERIFY(overlay.panel()->isVisible());
        const int collapsedHeight = overlay.panel()->height();

        overlay.setPreviewVisible(true);
        QApplication::processEvents();
        QVERIFY(preview->isVisible());
        QCOMPARE(preview->height(), 28);
        previewText->setFixedHeight(80);
        QTRY_COMPARE(preview->height(), 80);
        previewText->setFixedHeight(400);
        QTRY_COMPARE(preview->height(), host.height() / 3);
        QVERIFY(overlay.panel()->height() > collapsedHeight);
        QCOMPARE(log->height(), logHeight);
        QTRY_COMPARE(editor->mapTo(&host, QPoint()).y()
                         - overlay.panel()->geometry().bottom(), 1);

        const int originalEditorTop = editor->mapTo(&host, QPoint()).y();
        const int growth = 124 - 36;
        editor->setFixedHeight(124);
        // Offscreen Qt does not reliably propagate QWidget size hints to its
        // parent's layout. Explicitly grow the footer as the real composer
        // footer does, to test that the overlay tracks an actual upward move.
        footer->setFixedHeight(footer->height() + growth);
        layout->activate();
        QApplication::processEvents();
        QTRY_VERIFY(editor->mapTo(&host, QPoint()).y() < originalEditorTop);
        QTRY_COMPARE(editor->mapTo(&host, QPoint()).y()
                         - overlay.panel()->geometry().bottom(), 1);
        QCOMPARE(log->height(), logHeight - growth);
        overlay.setPreviewVisible(false);
        QApplication::processEvents();
        QVERIFY(!preview->isVisible());
        QCOMPARE(overlay.panel()->height(), collapsedHeight);

        // The overlay still observes the body as its layout is destroyed.
        overlay.setPreviewVisible(true);
        delete preview;
        QApplication::processEvents();
        QTRY_COMPARE(overlay.panel()->height(), collapsedHeight);
    }

    void focusTransitionsDoNotResizeChatViewport()
    {
        QWidget host;
        host.resize(520, 400);
        auto* mainLayout = new QVBoxLayout(&host);
        mainLayout->setContentsMargins(0, 0, 0, 0);
        mainLayout->setSpacing(2);

        QWidget log(&host);
        log.setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        mainLayout->addWidget(&log, 1);

        QWidget footer(&host);
        auto* footerLayout = new QVBoxLayout(&footer);
        // Simulate the editor being inset between attachment/send buttons.
        // The floating toolbar must still reach both chat edges.
        footerLayout->setContentsMargins(22, 0, 15, 0);
        footerLayout->setSpacing(0);
        mainLayout->addWidget(&footer);

        QWidget toolbar(&footer);
        toolbar.setObjectName(QStringLiteral("formattingToolbar"));
        auto* flow = new FlowLayout(&toolbar, 0, 1);
        for (int i = 0; i < 11; ++i) {
            auto* button = new QPushButton(QString::number(i), &toolbar);
            button->setFixedSize(35, 26);
            flow->addWidget(button);
        }
        footerLayout->addWidget(&toolbar);

        QWidget editor(&footer);
        editor.setFixedHeight(38);
        footerLayout->addWidget(&editor);

        FormattingToolbarOverlay overlay(host, editor, toolbar,
                                         *footerLayout);

        host.show();
        QApplication::processEvents();
        // Removing the toolbar from the footer must leave only the editor.
        QCOMPARE(footerLayout->indexOf(&toolbar), -1);
        QCOMPARE(toolbar.parentWidget(), overlay.panel());
        QVERIFY(editor.width() < host.width());
        QVERIFY(editor.mapTo(&host, QPoint()).x() > 0);
        const int viewportHeight = log.height();
        const int editorY = editor.mapTo(&host, QPoint()).y();

        overlay.setExpanded(true);
        QTest::qWait(150);
        QVERIFY(!overlay.panel()->isVisible());
        QEvent enterEditor(QEvent::Enter);
        QApplication::sendEvent(&editor, &enterEditor);
        QTest::qWait(150);
        QApplication::processEvents();
        QVERIFY(overlay.panel()->isVisible());
        QCOMPARE(log.height(), viewportHeight);
        QCOMPARE(editor.mapTo(&host, QPoint()).y(), editorY);
        QCOMPARE(overlay.panel()->width(), host.width());
        QCOMPARE(overlay.panel()->x(), 0);
        QVERIFY(overlay.panel()->geometry().bottom() < editorY);
        auto* frame = qobject_cast<QFrame*>(overlay.panel());
        QVERIFY(frame);
        QCOMPARE(frame->frameShape(), QFrame::NoFrame);
        QCOMPARE(frame->backgroundRole(), QPalette::Window);
        QVERIFY(frame->autoFillBackground());
        QCOMPARE(frame->layout()->contentsMargins(), QMargins());
        const int wideToolbarHeight = overlay.panel()->height();

        // Wrapping adds toolbar rows upward, not into the footer or log.
        host.resize(180, 400);
        QApplication::processEvents();
        QTest::qWait(20);
        QVERIFY(overlay.panel()->height() > wideToolbarHeight);
        QCOMPARE(overlay.panel()->width(), host.width());
        QCOMPARE(overlay.panel()->x(), 0);
        const int narrowViewportHeight = log.height();
        const int narrowEditorY = editor.mapTo(&host, QPoint()).y();

        QEvent leaveEditor(QEvent::Leave);
        QApplication::sendEvent(&editor, &leaveEditor);
        QEvent enterPanel(QEvent::Enter);
        QApplication::sendEvent(overlay.panel(), &enterPanel);
        QTest::qWait(150);
        QVERIFY(overlay.panel()->isVisible());
        overlay.setExpanded(false);
        QTRY_VERIFY(!overlay.panel()->isVisible());
        QCOMPARE(log.height(), narrowViewportHeight);
        QCOMPARE(editor.mapTo(&host, QPoint()).y(), narrowEditorY);

        // Focus returns with the pointer outside both regions: still hidden.
        overlay.setExpanded(true);
        QTest::qWait(150);
        QVERIFY(!overlay.panel()->isVisible());
        QApplication::sendEvent(&editor, &enterEditor);
        QTest::qWait(150);
        QApplication::processEvents();
        QVERIFY(overlay.panel()->isVisible());
        QCOMPARE(log.height(), narrowViewportHeight);
        QCOMPARE(editor.mapTo(&host, QPoint()).y(), narrowEditorY);

        // Some window managers deliver only the ChatArea's Leave when the
        // pointer crosses the native window edge, never QTextEdit::Leave.
        // A cached editor-hover state must not keep the overlay alive.
        // Check the animation target synchronously: waiting only for a
        // hidden panel could pass because of the independent boundary timer.
        auto* animation = overlay.findChild<QVariantAnimation*>(
            QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(animation);
        QCOMPARE(animation->endValue().toReal(), qreal(1.0));
        QEvent leaveHost(QEvent::Leave);
        QApplication::sendEvent(&host, &leaveHost);
        QCOMPARE(animation->endValue().toReal(), qreal(0.0));
        // The 110 ms animation depends on event-loop delivery, not elapsed
        // wall time on a busy CI worker.
        QTRY_VERIFY2(!overlay.panel()->isVisible(),
            qPrintable(QStringLiteral("Hide animation: state=%1, time=%2/%3, target=%4")
                .arg(int(animation->state())).arg(animation->currentTime())
                .arg(animation->duration()).arg(animation->endValue().toReal())));
        QCOMPARE(log.height(), narrowViewportHeight);
        QCOMPARE(editor.mapTo(&host, QPoint()).y(), narrowEditorY);
    }
};

QTEST_MAIN(FormattingToolbarOverlayTest)
#include "FormattingToolbarOverlayTest.moc"
