#include <QtTest>

#include <QAbstractScrollArea>
#include <QApplication>
#include <QPalette>
#include <QScopeGuard>
#include <QScrollBar>
#include <QScrollArea>
#include <QListWidget>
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

    void edgeButtonsTrackPositionAndTriggerRealSliderActions()
    {
        QAbstractScrollArea area;
        area.resize(320, 240);
        area.verticalScrollBar()->setRange(0, 100);
        area.verticalScrollBar()->setPageStep(20);
        area.show();
        settleEvents();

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
};

QTEST_MAIN(OverlayScrollBarManagerTest)
#include "OverlayScrollBarManagerTest.moc"
