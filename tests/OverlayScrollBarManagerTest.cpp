#include <QtTest>

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCursor>
#include <QEnterEvent>
#include <QGraphicsOpacityEffect>
#include <QWheelEvent>
#include <QPalette>
#include <QScopeGuard>
#include <QScrollBar>
#include <QScrollArea>
#include <QListWidget>
#include <QStandardItemModel>
#include <QTreeView>
#include <QVBoxLayout>
#include <QDialog>
#include <QToolButton>
#include <QWidget>

#include "ui/OverlayScrollBarManager.h"

namespace {

void settleEvents(int rounds = 6)
{
    for (int i = 0; i < rounds; ++i) {
        QCoreApplication::processEvents();
    }
}

void revealOverlay(QAbstractScrollArea& area)
{
    auto* overlay = area.findChild<QScrollBar*>(QStringLiteral("mattermostOverlayVerticalScrollBar"));
    QVERIFY(overlay);
    QEnterEvent enter(QPointF(1, 1), QPointF(1, 1), overlay->mapToGlobal(QPoint(1, 1)));
    QApplication::sendEvent(overlay, &enter);
    auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(overlay->graphicsEffect());
    QVERIFY(opacity);
    QTRY_VERIFY(opacity->opacity() > 0.9);
}

class WheelCountingArea : public QAbstractScrollArea
{
public:
    int wheels = 0;
    QPoint lastAngleDelta;
    QPoint lastPixelDelta;
    Qt::ScrollPhase lastPhase = Qt::NoScrollPhase;

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        ++wheels;
        lastAngleDelta = event->angleDelta();
        lastPixelDelta = event->pixelDelta();
        lastPhase = event->phase();
        event->accept();
    }
};

} // namespace

class InterceptedScrollArea : public QAbstractScrollArea
{
public:
    int intercepted = 0;
    bool handleBottomAction = true;

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == Mattermost::OverlayScrollToEndEvent::eventType()
            && handleBottomAction) {
            ++intercepted;
            event->accept();
            return true;
        }
        return QAbstractScrollArea::event(event);
    }
};

class OverlayScrollBarManagerTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        Mattermost::OverlayScrollBarManager::install(*qApp);
    }

    void nativeScrollBarSubtreeKeepsPlatformScrollBars()
    {
        QDialog dialog;
        Mattermost::OverlayScrollBarManager::useNativeScrollBars(dialog);
        auto* layout = new QVBoxLayout(&dialog);
        auto* body = new QWidget(&dialog);
        auto* columns = new QVBoxLayout(body);
        auto* sections = new QListWidget(body);
        for (int i = 0; i < 50; ++i) {
            sections->addItem(QString::number(i));
        }
        auto* area = new QScrollArea(body);
        auto* content = new QWidget;
        content->setMinimumHeight(1000);
        area->setWidget(content);
        area->setWidgetResizable(true);
        columns->addWidget(sections);
        columns->addWidget(area);
        layout->addWidget(body);
        dialog.resize(320, 240);
        dialog.show();
        settleEvents();

        for (auto* scroll : {static_cast<QAbstractScrollArea*>(sections),
                             static_cast<QAbstractScrollArea*>(area)}) {
            QCOMPARE(scroll->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
            QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
            QVERIFY(scroll->verticalScrollBar()->isVisible());
            QVERIFY(!scroll->findChild<QScrollBar*>(
                QStringLiteral("mattermostOverlayVerticalScrollBar")));
            QVERIFY(!scroll->findChild<QToolButton*>(
                QStringLiteral("mattermostOverlayScrollToEndButton")));
            scroll->verticalScrollBar()->triggerAction(QAbstractSlider::SliderToMaximum);
            QCOMPARE(scroll->verticalScrollBar()->value(), scroll->verticalScrollBar()->maximum());
        }

        // Other windows retain the existing overlays, even if the settings
        // dialog owns them.
        QDialog other(&dialog);
        QAbstractScrollArea ordinary(&other);
        ordinary.verticalScrollBar()->setRange(0, 100);
        other.show();
        ordinary.show();
        settleEvents();
        QVERIFY(ordinary.findChild<QScrollBar*>(
            QStringLiteral("mattermostOverlayVerticalScrollBar")));
    }

    void existingOverlayTracksViewportPalette()
    {
        const auto original = QApplication::palette();
        const auto restore = qScopeGuard([&] { QApplication::setPalette(original); });
        QPalette dark = original;
        dark.setColor(QPalette::Base, QColor("#192531"));
        dark.setColor(QPalette::Window, QColor("#202e3d"));
        QApplication::setPalette(dark);
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setValue(25);
        area.show();
        settleEvents();
        auto* overlay = area.findChild<QScrollBar*>(
            QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(overlay);
        const QString darkStyle = overlay->styleSheet();
        QVERIFY(darkStyle.contains(QStringLiteral("255, 255, 255")));
        QPalette light = dark;
        light.setColor(QPalette::Base, QColor("#f0edf6"));
        light.setColor(QPalette::Window, QColor("#e2deef"));
        QApplication::setPalette(light);
        QTRY_VERIFY(overlay->styleSheet() != darkStyle);
        QVERIFY(overlay->styleSheet().contains(QStringLiteral("0, 0, 0")));
        QCOMPARE(area.verticalScrollBar()->value(), 25);
        // A viewport-local palette may change without an area palette event.
        area.viewport()->setPalette(dark);
        QTRY_COMPARE(overlay->styleSheet(), darkStyle);
    }

    void leavingDuringRevealCancelsTheRevealAnimation()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.move(200, 200);
        QCursor::setPos(50, 50);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setPageStep(20);
        area.show();
        settleEvents();
        auto *overlay = area.findChild<QScrollBar *>(QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(overlay);
        auto *opacity = qobject_cast<QGraphicsOpacityEffect *>(overlay->graphicsEffect());
        QVERIFY(opacity);
        area.verticalScrollBar()->setValue(1);
        // Leave before the first reveal animation frame. A fade to the current
        // zero opacity must still stop the pending animation towards one.
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(area.viewport(), &leave);
        QTest::qWait(300);
        QVERIFY(opacity->opacity() < 0.01);
    }

    void lostLeaveDoesNotKeepOverlayVisible()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.move(200, 200);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setPageStep(20);
        area.show();
        settleEvents();
        auto *overlay = area.findChild<QScrollBar *>(QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(overlay);
        QCursor::setPos(overlay->mapToGlobal(overlay->rect().center()));
        QEnterEvent enter(QPointF(1, 1), QPointF(1, 1), overlay->mapToGlobal(QPoint(1, 1)));
        QApplication::sendEvent(overlay, &enter);
        auto *opacity = qobject_cast<QGraphicsOpacityEffect *>(overlay->graphicsEffect());
        QVERIFY(opacity);
        QTRY_VERIFY(opacity->opacity() > 0.9);
        // Simulate the missing Leave notification that can occur on geometry
        // changes or desktop/window transitions, rather than changing focus policy.
        class DropLeave : public QObject {
            bool eventFilter(QObject *, QEvent *event) override { return event->type() == QEvent::Leave; }
        } filter;
        qApp->installEventFilter(&filter);
        QCursor::setPos(area.mapToGlobal(QPoint(-50, -50)));
        QTRY_VERIFY_WITH_TIMEOUT(opacity->opacity() < 0.01, 4000);
        qApp->removeEventFilter(&filter);
    }

    void idleTreeDoesNotRevealOverlayAfterFade()
    {
        QStandardItemModel model(100, 1);
        QTreeView tree;
        tree.setModel(&model);
        tree.resize(320, 240);
        tree.show();
        settleEvents();
        QCursor::setPos(tree.viewport()->mapToGlobal(tree.viewport()->rect().center()));
        auto* bar = tree.findChild<QScrollBar*>(QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(bar);
        auto* opacity = qobject_cast<QGraphicsOpacityEffect*>(bar->graphicsEffect());
        QVERIFY(opacity);
        QTRY_VERIFY(opacity->opacity() > 0.9);
        QTRY_COMPARE(opacity->opacity(), 0.0);

        // Hiding the arrows can post a layout request after the last fade frame.
        QSignalSpy changes(opacity, &QGraphicsOpacityEffect::opacityChanged);
        QCoreApplication::postEvent(&tree, new QEvent(QEvent::LayoutRequest));
        QVERIFY(!changes.wait(250));
        tree.verticalScrollBar()->setValue(1);
        QTRY_VERIFY(opacity->opacity() > 0.9);
    }

    void onlyBadgedActionSurvivesFade()
    {
        WheelCountingArea area;
        area.resize(400, 320);
        area.move(200, 200);
        QCursor::setPos(50, 50);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setValue(50);
        area.show();
        settleEvents();
        auto* top = area.findChild<QToolButton*>(QStringLiteral("mattermostOverlayScrollToStartButton"));
        auto* bottom = area.findChild<QToolButton*>(QStringLiteral("mattermostOverlayScrollToEndButton"));
        auto* guard = area.findChild<QWidget*>(QStringLiteral("mattermostOverlayScrollToEndGuard"));
        auto* badge = area.findChild<QWidget*>(QStringLiteral("mattermostOverlayBottomBadge"));
        QVERIFY(top && bottom && guard && badge);
        QVERIFY(!top->isVisible() && !bottom->isVisible() && !guard->isVisible());
        revealOverlay(area);
        QVERIFY(top->isVisible() && bottom->isVisible() && guard->isVisible());
        area.setProperty("mattermostOverlayBottomBadgeText", QStringLiteral("3"));
        QTRY_VERIFY(!top->isVisible());
        QVERIFY(bottom->isVisible() && guard->isVisible() && badge->isVisible());
        area.setProperty("mattermostOverlayBottomBadgeText", QString());
        QVERIFY(!bottom->isVisible() && !guard->isVisible() && !badge->isVisible());
        area.setProperty("mattermostOverlayBottomBadgeText", QStringLiteral("1"));
        QVERIFY(!top->isVisible() && bottom->isVisible() && badge->isVisible());
        QWheelEvent wheel(QPointF(1, 1), QPointF(bottom->mapToGlobal(QPoint(1, 1))),
                          QPoint(0, -7), QPoint(), Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
        QApplication::sendEvent(bottom, &wheel);
        QCOMPARE(area.wheels, 1);
        QCOMPARE(area.lastPixelDelta, QPoint(0, -7));
        QCOMPARE(area.lastPhase, Qt::ScrollUpdate);
        QTRY_VERIFY(top->isVisible());
    }

    void edgeButtonsTrackPositionAndTriggerRealSliderActions()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setPageStep(20);
        area.show();
        settleEvents();
        revealOverlay(area);

        auto* toStart = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToStartButton"));
        auto* toEnd = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToEndButton"));
        QVERIFY(toStart);
        QVERIFY(toEnd);

        QVERIFY(!toStart->isVisible());
        QVERIFY(toEnd->isVisible());

        area.verticalScrollBar()->setValue(50);
        settleEvents();
        QVERIFY(toStart->isVisible());
        QVERIFY(toEnd->isVisible());

        QTest::mouseClick(toEnd, Qt::LeftButton);
        settleEvents();
        QCOMPARE(area.verticalScrollBar()->value(),
                 area.verticalScrollBar()->maximum());
        QVERIFY(toStart->isVisible());
        QVERIFY(!toEnd->isVisible());

        area.verticalScrollBar()->setValue(50);
        settleEvents();
        QTest::mouseClick(toStart, Qt::LeftButton);
        settleEvents();
        QCOMPARE(area.verticalScrollBar()->value(),
                 area.verticalScrollBar()->minimum());
    }

    void customEndActionAndGenericBadgeDoNotChangeOrdinaryScrollAreas()
    {
        InterceptedScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setValue(25);
        area.show();
        settleEvents();
        revealOverlay(area);

        auto* button = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToEndButton"));
        auto* badge = area.findChild<QWidget*>(
            QStringLiteral("mattermostOverlayBottomBadge"));
        QVERIFY(button);
        QVERIFY(badge);
        QVERIFY(button->isVisible());
        QVERIFY(!badge->isVisible());

        area.setProperty("mattermostOverlayBottomBadgeText",
                         QStringLiteral("128"));
        settleEvents();
        QCOMPARE(area.property("mattermostOverlayBottomBadgeText").toString(),
                 QStringLiteral("128"));
        QVERIFY(badge->isVisible());
        // QWidget::mapTo(parent) requires an actual ancestor, not a sibling.
        // The guard and button share the area as their direct parent.
        auto* guard = badge->parentWidget();
        QVERIFY(guard);
        QCOMPARE(guard->parentWidget(), button->parentWidget());
        const int buttonTopInGuard =
            button->geometry().top() - guard->geometry().top();
        QVERIFY(badge->geometry().bottom() < buttonTopInGuard);

        QTest::mouseClick(button, Qt::LeftButton);
        settleEvents();
        QCOMPARE(area.intercepted, 1);
        QCOMPARE(area.verticalScrollBar()->value(), 25);

        area.handleBottomAction = false;
        QTest::mouseClick(button, Qt::LeftButton);
        settleEvents();
        QCOMPARE(area.verticalScrollBar()->value(), 100);
        QVERIFY(!badge->isVisible());
        area.setProperty("mattermostOverlayBottomBadgeText", QString());
        QCOMPARE(area.property("mattermostOverlayBottomBadgeText").toString(),
                 QString());
    }

    void edgeButtonGuardsInterceptTheSurroundingArea()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setValue(50);
        area.show();
        settleEvents();
        revealOverlay(area);

        auto* button = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToEndButton"));
        auto* guard = area.findChild<QWidget*>(
            QStringLiteral("mattermostOverlayScrollToEndGuard"));
        QVERIFY(button);
        QVERIFY(guard);
        QVERIFY(button->isVisible());
        QVERIFY(guard->isVisible());
        QCOMPARE(button->parentWidget(), static_cast<QWidget*>(&area));
        QCOMPARE(guard->size(), button->size() * 3);
        QCOMPARE(button->pos(), guard->pos() + QPoint(button->width(), button->height()));
        QVERIFY(Mattermost::OverlayScrollBarManager::isEdgeNavigationExclusion(guard));
        QVERIFY(Mattermost::OverlayScrollBarManager::isEdgeNavigationExclusion(button));
        QVERIFY(!Mattermost::OverlayScrollBarManager::isEdgeNavigationExclusion(area.viewport()));

        // Check an empty part of the halo, to the left of the actual glyph.
        const QPoint haloPoint = guard->mapTo(&area, QPoint(2, guard->height() / 2));
        QCOMPARE(area.childAt(haloPoint), guard);
        QCOMPARE(area.childAt(button->geometry().center()), static_cast<QWidget*>(button));

        // The long overlay scrollbar must win over the halo at the right
        // edge; without this stacking order its thumb cannot be dragged.
        auto* overlay = area.findChild<QScrollBar*>(
            QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(overlay);
        const QPoint thumbSidePoint(overlay->geometry().center().x(),
                                    guard->geometry().top() + 3);
        QCOMPARE(area.childAt(thumbSidePoint), static_cast<QWidget*>(overlay));

        area.verticalScrollBar()->setValue(area.verticalScrollBar()->maximum());
        settleEvents();
        QVERIFY(!guard->isVisible());
        QVERIFY(!button->isVisible());
    }

    void edgeNavigationButtonsCanBeDisabledTogether()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setValue(50);
        Mattermost::OverlayScrollBarManager::setEdgeNavigationButtonsEnabled(
            area, false);
        area.show();
        settleEvents();
        revealOverlay(area);

        auto* toStart = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToStartButton"));
        auto* toEnd = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToEndButton"));
        QVERIFY(toStart);
        QVERIFY(toEnd);
        QVERIFY(!toStart->isVisible());
        QVERIFY(!toEnd->isVisible());

        auto* overlay = area.findChild<QScrollBar*>(
            QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(overlay);
        QVERIFY(overlay->isVisible());

        Mattermost::OverlayScrollBarManager::setEdgeNavigationButtonsEnabled(
            area, true);
        settleEvents();
        QVERIFY(toStart->isVisible());
        QVERIFY(toEnd->isVisible());
    }

    void startActionCanBeDisabledWithoutAffectingEndAction()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setValue(50);
        Mattermost::OverlayScrollBarManager::setScrollToStartButtonEnabled(area, false);
        area.show();
        settleEvents();
        revealOverlay(area);

        auto* toStart = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToStartButton"));
        auto* toEnd = area.findChild<QToolButton*>(
            QStringLiteral("mattermostOverlayScrollToEndButton"));
        QVERIFY(toStart);
        QVERIFY(toEnd);
        QVERIFY(!toStart->isVisible());
        QVERIFY(toEnd->isVisible());

        Mattermost::OverlayScrollBarManager::setScrollToStartButtonEnabled(area, true);
        settleEvents();
        QVERIFY(toStart->isVisible());
    }

    void wheelOverOverlayIsHandledByTheAreaItself()
    {
        WheelCountingArea area;
        area.resize(240, 140);
        area.verticalScrollBar()->setRange(0, 1000);
        area.show();
        settleEvents();
        auto *overlay = area.findChild<QScrollBar *>(
            QStringLiteral("mattermostOverlayVerticalScrollBar"));
        QVERIFY(overlay);
        QVERIFY(overlay->isVisible());

        const QPoint local(overlay->width() / 2, overlay->height() / 2);
        QWheelEvent wheel(QPointF(local), QPointF(overlay->mapToGlobal(local)), QPoint(),
                          QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(overlay, &wheel);

        // The area's own wheel handling decides the distance; the overlay's
        // QScrollBar wheel step (singleStep * wheelScrollLines) is bypassed.
        QCOMPARE(area.wheels, 1);
        QCOMPARE(area.lastAngleDelta, QPoint(0, -120));
        QCOMPARE(area.verticalScrollBar()->value(), 0);
        QVERIFY(wheel.isAccepted());
    }
};

QTEST_MAIN(OverlayScrollBarManagerTest)
#include "OverlayScrollBarManagerTest.moc"
