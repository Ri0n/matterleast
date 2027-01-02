#include <QtTest>

#include <QCoreApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPalette>
#include <QSplitter>
#include <QSplitterHandle>
#include <QWidget>

#include "ui/ThinSplitter.h"

using namespace Mattermost;

class ThinSplitterTest : public QObject
{
    Q_OBJECT

private slots:
    void horizontalHandleOverlapsOnlyFollowingPane()
    {
        ThinSplitter splitter(Qt::Horizontal);
        splitter.resize(420, 180);

        auto* left = new QWidget;
        auto* right = new QWidget;
        splitter.addWidget(left);
        splitter.addWidget(right);
        splitter.setSizes({200, 220});
        splitter.show();
        QCoreApplication::processEvents();

        QSplitterHandle* handle = splitter.handle(1);
        QVERIFY(handle);

        QCOMPARE(splitter.handleWidth(), ThinSplitter::VisibleHandleExtent);
        QCOMPARE(right->geometry().left() - left->geometry().right() - 1,
                 ThinSplitter::VisibleHandleExtent);
        QCOMPARE(handle->geometry().left(), left->geometry().right() + 1);
        QCOMPARE(handle->contentsRect().width(), ThinSplitter::VisibleHandleExtent);
        QCOMPARE(handle->geometry().right() - right->geometry().left() + 1,
                 ThinSplitter::TrailingHitPadding);
        QCOMPARE(handle->mask().boundingRect(), handle->contentsRect());
        QVERIFY(handle->testAttribute(Qt::WA_MouseNoMask));
    }

    void verticalHandleOverlapsOnlyFollowingPane()
    {
        ThinSplitter splitter(Qt::Vertical);
        splitter.resize(240, 420);

        auto* top = new QWidget;
        auto* bottom = new QWidget;
        splitter.addWidget(top);
        splitter.addWidget(bottom);
        splitter.setSizes({200, 220});
        splitter.show();
        QCoreApplication::processEvents();

        QSplitterHandle* handle = splitter.handle(1);
        QVERIFY(handle);

        QCOMPARE(bottom->geometry().top() - top->geometry().bottom() - 1,
                 ThinSplitter::VisibleHandleExtent);
        QCOMPARE(handle->geometry().top(), top->geometry().bottom() + 1);
        QCOMPARE(handle->contentsRect().height(), ThinSplitter::VisibleHandleExtent);
        QCOMPARE(handle->geometry().bottom() - bottom->geometry().top() + 1,
                 ThinSplitter::TrailingHitPadding);
        QCOMPARE(handle->mask().boundingRect(), handle->contentsRect());
        QVERIFY(handle->testAttribute(Qt::WA_MouseNoMask));
    }

    void handleRemainsDraggableAfterLayoutChanges_data()
    {
        QTest::addColumn<int>("orientation");
        QTest::addColumn<int>("extent");
        QTest::newRow("horizontal") << int(Qt::Horizontal) << 1;
        QTest::newRow("sidebar") << int(Qt::Horizontal) << 0;
        QTest::newRow("vertical") << int(Qt::Vertical) << 1;
    }

    void handleRemainsDraggableAfterLayoutChanges()
    {
        QFETCH(int, orientation);
        const bool horizontal = orientation == int(Qt::Horizontal);
        ThinSplitter splitter(static_cast<Qt::Orientation>(orientation));
        QFETCH(int, extent);
        splitter.setHandleWidth(extent);
        splitter.resize(420, 420);
        auto* first = new QWidget;
        auto* second = new QWidget;
        splitter.addWidget(first);
        splitter.addWidget(second);
        splitter.setChildrenCollapsible(false);
        splitter.setSizes({200, 219});
        splitter.show();
        QCoreApplication::processEvents();

        auto drag = [&](int delta) {
            auto* handle = splitter.handle(1);
            QVERIFY(handle);
            QVERIFY(handle->isVisible());
            QCOMPARE(horizontal ? handle->contentsRect().width() : handle->contentsRect().height(), extent);
            // Start inside the invisible trailing hit area, not on the
            // one-pixel painted separator. Check widget hit testing as well
            // as QSplitterHandle's drag implementation.
            const QPoint local = horizontal
                ? QPoint(handle->width() - 2, handle->height() / 2)
                : QPoint(handle->width() / 2, handle->height() - 2);
            QVERIFY(!handle->contentsRect().contains(local));
            QCOMPARE(splitter.childAt(handle->mapTo(&splitter, local)),
                     static_cast<QWidget*>(handle));

            const int before = splitter.sizes().first();
            QSignalSpy moved(&splitter, &QSplitter::splitterMoved);
            const QPoint target = handle->mapToGlobal(local)
                + (horizontal ? QPoint(delta, 0) : QPoint(0, delta));
            QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, local);
            // Explicit held-button motion also works on offscreen CI, where
            // moving the native cursor is not a reliable drag simulation.
            const QPoint position = handle->mapFromGlobal(target);
            QMouseEvent motion(QEvent::MouseMove, QPointF(position),
                               QPointF(handle->mapTo(handle->window(), position)),
                               QPointF(target), Qt::NoButton, Qt::LeftButton,
                               Qt::NoModifier);
            QCoreApplication::sendEvent(handle, &motion);
            QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier,
                                handle->mapFromGlobal(target));
            QVERIFY(!moved.isEmpty());
            QVERIFY(qAbs(splitter.sizes().first() - before - delta) <= 2);
        };

        drag(35);
        second->hide();
        QCoreApplication::processEvents();
        second->show();
        splitter.resize(480, 480);
        QCoreApplication::processEvents();
        splitter.setSizes({240, 239});
        drag(-35);
        splitter.hide();
        splitter.show();
        QCoreApplication::processEvents();
        drag(30);
        if (horizontal) {
            splitter.setLayoutDirection(Qt::RightToLeft);
            QCoreApplication::processEvents();
            auto* handle = splitter.handle(1);
            QCOMPARE(handle->contentsMargins().left(), ThinSplitter::TrailingHitPadding);
            QCOMPARE(handle->contentsMargins().right(), 0);
            QCOMPARE(handle->contentsRect().width(), extent);
            QCOMPARE(splitter.childAt(handle->mapTo(&splitter, QPoint(1, 8))), static_cast<QWidget*>(handle));
        }
    }

    void separatorStaysVisibleInDarkTheme()
    {
        ThinSplitter splitter(Qt::Horizontal);
        splitter.addWidget(new QWidget);
        splitter.addWidget(new QWidget);
        splitter.resize(420, 160);

        QPalette dark = splitter.palette();
        dark.setColor(QPalette::Window, QColor(24, 25, 26));
        dark.setColor(QPalette::WindowText, QColor(220, 222, 224));
        dark.setColor(QPalette::Mid, QColor(34, 35, 36));
        splitter.setPalette(dark);
        splitter.show();
        QCoreApplication::processEvents();

        QSplitterHandle* handle = splitter.handle(1);
        QVERIFY(handle);
        const QImage darkLine = handle->grab(handle->contentsRect()).toImage();
        QVERIFY(!darkLine.isNull());
        const QColor darkColor = darkLine.pixelColor(0, darkLine.height() / 2);
        QVERIFY2(darkColor.lightness() > dark.color(QPalette::Mid).lightness() + 25,
                 "Dark theme separator should be more visible than QPalette::Mid");
        QCOMPARE(handle->contentsRect().width(), ThinSplitter::VisibleHandleExtent);

        // A deliberately subtle Chat divider must bypass the native contrast fallback.
        QPalette explicitDivider;
        explicitDivider.setColor(QPalette::Mid, QColor(30, 31, 32));
        handle->setPalette(explicitDivider);
        const auto custom = handle->grab(handle->contentsRect()).toImage();
        QCOMPARE(custom.pixelColor(0, custom.height() / 2), explicitDivider.color(QPalette::Mid));
        handle->setPalette(QPalette());

        dark.setColor(QPalette::Mid, QColor(48, 64, 80));
        splitter.setPalette(dark);
        const QImage themedLine = handle->grab(handle->contentsRect()).toImage();
        QCOMPARE(themedLine.pixelColor(0, themedLine.height() / 2), dark.color(QPalette::Mid));

        QPalette light = dark;
        light.setColor(QPalette::Window, QColor(245, 245, 245));
        light.setColor(QPalette::WindowText, QColor(35, 35, 35));
        light.setColor(QPalette::Mid, QColor(175, 175, 175));
        splitter.setPalette(light);
        QCoreApplication::processEvents();
        const QImage lightLine = handle->grab(handle->contentsRect()).toImage();
        QVERIFY(!lightLine.isNull());
        QCOMPARE(lightLine.pixelColor(0, lightLine.height() / 2),
                 light.color(QPalette::Mid));
    }

    void legacyHandleWidthStateCannotWidenLayoutHandle()
    {
        QSplitter legacy(Qt::Horizontal);
        legacy.setHandleWidth(4);
        legacy.addWidget(new QWidget);
        legacy.addWidget(new QWidget);
        const QByteArray legacyState = legacy.saveState();

        ThinSplitter splitter(Qt::Horizontal);
        splitter.addWidget(new QWidget);
        splitter.addWidget(new QWidget);
        QVERIFY(splitter.restoreState(legacyState));

        // Production resets the public property after restore so subsequent
        // saves converge to 1 px. The custom handle itself is also fixed to
        // one layout pixel, so even a legacy state cannot make a visible gap.
        splitter.setHandleWidth(ThinSplitter::VisibleHandleExtent);
        QCOMPARE(splitter.handle(1)->sizeHint().width(),
                 ThinSplitter::VisibleHandleExtent);
    }
};

QTEST_MAIN(ThinSplitterTest)
#include "ThinSplitterTest.moc"
