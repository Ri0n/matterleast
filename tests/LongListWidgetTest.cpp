#include <QtTest>
#include <QApplication>
#include <QScopeGuard>

#include <algorithm>
#include <functional>
#include <utility>

#include <QEvent>
#include <QScrollBar>
#include <QScroller>
#include <QKeyEvent>
#include <QWheelEvent>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QEnterEvent>
#endif

#include "widgets/LongListWidget.h"
#include "ui/WidgetPreviewRequests.h"

namespace {

void settleEvents(int rounds = 8)
{
    for (int i = 0; i < rounds; ++i) {
        QCoreApplication::processEvents();
    }
}

void sendEnterEvent(QWidget* widget)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPointF local(1.0, 1.0);
    const QPointF global = widget->mapToGlobal(QPoint(1, 1));
    QEnterEvent event(local, local, global);
#else
    QEvent event(QEvent::Enter);
#endif
    QCoreApplication::sendEvent(widget, &event);
}

class VariableRow : public QWidget
{
public:
    explicit VariableRow(int height, QWidget* parent = nullptr)
        : QWidget(parent)
        , hintHeight(height)
    {
    }

    QSize sizeHint() const override
    {
        return QSize(420, hintHeight);
    }

    QSize minimumSizeHint() const override
    {
        return sizeHint();
    }

    void setHintHeight(int height)
    {
        hintHeight = height;
        updateGeometry();
    }

    std::function<void()> onNextResize;
    int firstShowWidth = -1;

    void showEvent(QShowEvent* event) override
    {
        if (firstShowWidth < 0)
            firstShowWidth = width();
        QWidget::showEvent(event);
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (auto callback = std::exchange(onNextResize, {})) {
            callback();
        }
    }

private:
    int hintHeight = 1;
};

class TestLongListWidget : public Mattermost::LongListWidget
{
public:
    using Mattermost::LongListWidget::LongListWidget;
    using Mattermost::LongListWidget::hoverHighlightOverlayColor;
    using Mattermost::LongListWidget::setLeadingSpacer;
    void step(int direction) { scrollToUserBottom(adjacentBottomIndex(direction), direction); }

    void setSyntheticHeight(int index, int height)
    {
        syntheticHeights[index] = height;
        if (auto* row = static_cast<VariableRow*>(itemWidget(index))) {
            row->setHintHeight(height);
            // A real PostWidget emits dimensionsChanged after asynchronous
            // content reflow. Drive the same public invalidation path explicitly
            // rather than depending on platform-specific updateGeometry events.
            itemsChanged(index, index);
        }
    }

    void setFactoryHeight(int index, int height)
    {
        syntheticHeights[index] = height;
    }

    void setDeferredFactoryHeight(int index, int initialHeight, int settledHeight)
    {
        syntheticHeights[index] = initialHeight;
        deferredHeights[index] = settledHeight;
    }

    void retainHoverHighlight(QWidget* widget)
    {
        setHoverHighlightOverride(widget);
    }

    QWidget* retainedHoverHighlight() const
    {
        return hoverHighlightOverrideWidget();
    }

    bool updatesEnabledWhenDestroyed = true;
    int destroyedHeight = -1;

protected:
    QWidget* createItemWidget(int index) override
    {
        auto* row =
            new VariableRow(syntheticHeights.value(index, defaultItemHeight()));
        if (deferredHeights.contains(index)) {
            const int settledHeight = deferredHeights.take(index);
            QTimer::singleShot(0, row, [row, settledHeight] {
                row->setHintHeight(settledHeight);
            });
        }
        return row;
    }

    void destroyItemWidget(int index, QWidget* widget) override
    {
        updatesEnabledWhenDestroyed = viewport()->updatesEnabled();
        destroyedHeight = widget ? widget->height() : -1;
        LongListWidget::destroyItemWidget(index, widget);
    }

private:
    QHash<int, int> syntheticHeights;
    QHash<int, int> deferredHeights;
};

} // namespace

class LongListWidgetTest : public QObject
{
    Q_OBJECT

private slots:
    void firstShowUsesViewportWidth()
    {
        TestLongListWidget list;
        list.resize(520, 280);
        list.show();
        list.setItemCount(1);
        list.setRangeAvailable(0, 0);
        QTRY_VERIFY(list.itemWidget(0));
        const auto* row = static_cast<VariableRow*>(list.itemWidget(0));
        QCOMPARE(row->firstShowWidth, list.viewport()->width());
    }

    void stepBetweenMessageBottoms()
    {
        TestLongListWidget list;
        list.resize(500, 300);
        list.setDefaultItemHeight(80);
        list.setFactoryHeight(8, 420);
        list.setItemCount(16);
        list.setRangeAvailable(0, 15);
        list.show();
        list.scrollToIndex(7, TestLongListWidget::Alignment::Bottom);
        settleEvents();
        list.scrollToIndex(7, TestLongListWidget::Alignment::Bottom);
        auto* bar = list.verticalScrollBar();
        const int start = bar->value();
        QSignalSpy steps(&list, &Mattermost::LongListWidget::userScrollStep);
        bar->setValue(start + 10);
        list.setSmoothScrollingEnabled(false);
        list.step(-1);
        QCOMPARE(bar->value(), start);
        bar->setValue(start + 10);
        list.step(1);
        QCOMPARE(bar->value(), start + 420);
        list.step(1);
        QCOMPARE(bar->value(), start + 500);
        list.step(-1);
        list.step(-1);
        QCOMPARE(bar->value(), start);
        QCOMPARE(steps.count(), 5);

        list.setSmoothScrollingEnabled(true);
        steps.clear();
        list.step(1);
        QCOMPARE(bar->value(), start);
        list.step(1);
        QTRY_COMPARE(bar->value(), start + 500);
        QVERIFY(steps.count() > 1);
        list.step(-1);
        list.step(-1);
        QTRY_COMPARE(bar->value(), start);
        list.step(1);
        list.step(-1);
        QTest::qWait(220);
        QCOMPARE(bar->value(), start);
        list.scrollToEnd();
        list.step(1);
        QCOMPARE(bar->value(), bar->maximum());
        bar->setValue(0);
        list.step(-1);
        QCOMPARE(bar->value(), 0);
    }

    void resizeKeepsClippedReadingEdge()
    {
        using Anchor = TestLongListWidget::ResizeAnchor;
        for (const auto edge : { Anchor::Top, Anchor::Bottom }) {
            TestLongListWidget list;
            list.setResizeAnchor(edge);
            list.resize(510, 300);
            list.setDefaultItemHeight(85);
            list.setItemCount(100);
            list.setRangeAvailable(0, 99);
            list.show();
            list.scrollToIndex(50, TestLongListWidget::Alignment::Top);
            settleEvents();
            auto* bar = list.verticalScrollBar();
            bar->setValue(bar->value() + 13);
            settleEvents();
            const bool top = edge == Anchor::Top;
            const int index = top ? list.visibleRange().first : list.visibleRange().last;
            const auto position = [&] {
                const auto* row = list.itemWidget(index);
                return top ? row->y() : row->y() + row->height() - list.viewport()->height();
            };
            QVERIFY(list.itemWidget(index));
            const int before = position();
            for (const QSize size : { QSize(360, 370), QSize(570, 250), QSize(510, 300) }) {
                list.resize(size);
                settleEvents();
                QVERIFY(list.itemWidget(index));
                QCOMPARE(position(), before);
                QVERIFY(!list.isAtEnd());
            }
        }
    }

    void estimatesFollowStructuralChangesAndRespectMeasurements()
    {
        QVector<int> estimates{30, 40, 50};
        QVector<int> lookups;
        TestLongListWidget list(nullptr, [&](int index) {
            lookups.append(index);
            return estimates.at(index);
        });
        list.resize(400, 300);
        list.setItemCount(3);
        QCOMPARE(list.contentHeight(), qint64(120));
        list.setFactoryHeight(1, 90);
        list.setRangeAvailable(1, 1);
        list.show();
        settleEvents();
        QVERIFY(list.itemWidget(1));
        QCOMPARE(list.contentHeight(), qint64(170));

        lookups.clear();
        estimates.append(60);
        list.insertItems(3, 1);
        QCOMPARE(lookups, QVector<int>{3});
        QCOMPARE(list.contentHeight(), qint64(230));

        estimates.prepend(20);
        list.insertItems(0, 1);
        QCOMPARE(list.contentHeight(), qint64(250));
        estimates[2] = 45;
        list.setDefaultItemHeight(72);
        QCOMPARE(list.contentHeight(), qint64(250));
        list.setRangeAvailable(2, 2, false);
        QCOMPARE(list.contentHeight(), qint64(205));
    }

    void payloadEvictionPreservesMeasuredHeight()
    {
        TestLongListWidget list;
        list.resize(400, 300);
        list.setDefaultItemHeight(60);
        list.setFactoryHeight(10, 150);
        list.setItemCount(30);
        list.setRangeAvailable(0, 29);
        list.show();
        list.scrollToIndex(10, Mattermost::LongListWidget::Alignment::Top);
        settleEvents();
        QVERIFY(list.itemWidget(10));
        QCOMPARE(list.itemWidget(10)->height(), 150);
        const auto before = list.contentHeight();
        list.setRangeAvailable(10, 10, false, TestLongListWidget::Measurement::Preserve);
        settleEvents();
        QVERIFY(!list.itemWidget(10));
        QCOMPARE(list.contentHeight(), before);
        list.setRangeAvailable(10, 10, true);
        settleEvents();
        QVERIFY(list.itemWidget(10));
        QCOMPARE(list.itemWidget(10)->height(), 150);
        QCOMPARE(list.contentHeight(), before);
    }

    void wheelLineTracksLiveFontInsteadOfRowHeight()
    {
        const int lines = QApplication::wheelScrollLines();
        const auto restore = qScopeGuard([lines] { QApplication::setWheelScrollLines(lines); });
        QApplication::setWheelScrollLines(3);
        TestLongListWidget list;
        list.resize(420, 360);
        list.setFactoryHeight(0, 3000);
        list.setItemCount(1);
        list.setRangeAvailable(0, 0);
        list.show();
        list.scrollToIndex(0, Mattermost::LongListWidget::Alignment::Top);
        settleEvents();
        auto* bar = list.verticalScrollBar();
        QVERIFY(bar->maximum() > 2000);
        for (int estimate : {60, 600}) {
            list.setDefaultItemHeight(estimate);
            for (int pixels : {14, 26}) {
                QFont font = list.font();
                font.setPixelSize(pixels);
                list.setFont(font);
                const int before = bar->value();
                QWheelEvent pulse(QPointF(5, 5), QPointF(5, 5), QPoint(), QPoint(0, -120),
                                  Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                QApplication::sendEvent(list.viewport(), &pulse);
                QCOMPARE(bar->value() - before, 3 * list.fontMetrics().lineSpacing());
            }
        }
    }

    void wheelNotchNormalizesMouseAndTouchpad()
    {
        struct AcceleratedList : TestLongListWidget {
            bool animateWheelSteps() const override { return true; }
        } list;
        list.setSmoothScrollingEnabled(false);
        QFont font = list.font();
        font.setPixelSize(17);
        list.setFont(font);
        list.resize(420, 300);
        list.setDefaultItemHeight(60);
        list.setItemCount(200);
        list.setRangeAvailable(0, 199);
        list.show();
        list.scrollToIndex(100, Mattermost::LongListWidget::Alignment::Top);
        settleEvents(16);

        QScrollBar* bar = list.verticalScrollBar();
        const int originalLines = QApplication::wheelScrollLines();
        const auto restore = qScopeGuard([originalLines] { QApplication::setWheelScrollLines(originalLines); });
        QApplication::setWheelScrollLines(5);
        const int expected = 5 * list.fontMetrics().lineSpacing();
        QVERIFY(expected > 0);
        const auto wheel = [&list](QPoint pixelDelta, QPoint angleDelta, Qt::ScrollPhase phase) {
            QWheelEvent event(QPointF(5, 5), QPointF(list.viewport()->mapToGlobal(QPoint(5, 5))),
                              pixelDelta, angleDelta, Qt::NoButton, Qt::NoModifier, phase, false);
            QCoreApplication::sendEvent(list.viewport(), &event);
            QVERIFY(event.isAccepted());
        };

        // The list publishes only the applied position, never the tentative Qt target.
        QSignalSpy changes(bar, &QScrollBar::valueChanged);
        int before = bar->value();
        wheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase);
        QCOMPARE(bar->value() - before, expected);

        QCOMPARE(changes.size(), 1);

        // High-resolution wheel: three partial events add up to one notch.
        before = bar->value();
        for (int i = 0; i < 3; ++i)
            wheel(QPoint(), QPoint(0, -40), Qt::NoScrollPhase);
        QVERIFY(std::abs(bar->value() - before - expected) <= 1);

        // A notched wheel reporting a small pixelDelta (as on Wayland) still
        // travels a full notch rather than the tiny pixel amount.
        before = bar->value();
        wheel(QPoint(0, -15), QPoint(0, -120), Qt::NoScrollPhase);
        QVERIFY(std::abs(bar->value() - before - expected) <= 1);

        // Live settings and Qt's one-page cap must also apply without recreating the list.
        QApplication::setWheelScrollLines(1);
        before = bar->value();
        wheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase);
        QCOMPARE(bar->value() - before, expected / 5);
        before = bar->value();
        wheel(QPoint(), QPoint(0, -2400), Qt::NoScrollPhase);
        QCOMPARE(bar->value() - before, bar->pageStep());

        // Touchpad gestures keep their precise 1:1 pixel deltas.
        before = bar->value();
        wheel(QPoint(0, -7), QPoint(0, -56), Qt::ScrollUpdate);
        QCOMPARE(bar->value() - before, 7);

        list.setSmoothScrollingEnabled(true);
        list.scrollToEnd();
        settleEvents();
        QSignalSpy steps(&list, &Mattermost::LongListWidget::userScrollStep);
        wheel(QPoint(), QPoint(0, -120), Qt::NoScrollPhase);
        QCOMPARE(bar->value(), bar->maximum());
        QCOMPARE(steps.size(), 1);
        QCOMPARE(steps.first().first().toInt(), 1);
    }

    void acceleratedWheelAccumulatesAndStopsOnNavigation()
    {
        struct AcceleratedList : TestLongListWidget {
            bool animateWheelSteps() const override { return true; }
        } list;
        list.resize(460, 320);
        list.setDefaultItemHeight(80);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        list.scrollToEnd();
        settleEvents();
        auto* bar = list.verticalScrollBar();
        const int bottom = bar->value();
        const int notch = list.fontMetrics().lineSpacing() * QApplication::wheelScrollLines();
        QVERIFY(bottom > 2 * notch);
        const auto up = [&] {
            QWheelEvent pulse(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120),
                              Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(list.viewport(), &pulse);
        };
        up();
        up();
        QCOMPARE(bar->value(), bottom);
        QTRY_COMPARE(bar->value(), bottom - 2 * notch);

        // High-rate wheel events must leave animation frames time to run.
        // Observe movement before stopping the input, not just the final offset.
        const int beforeBurst = bar->value();
        QTimer burst;
        burst.setTimerType(Qt::PreciseTimer);
        connect(&burst, &QTimer::timeout, &list, up);
        burst.start(1);
        QTRY_VERIFY_WITH_TIMEOUT(bar->value() < beforeBurst, 1000);
        burst.stop();
        up();
        list.scrollToEnd();
        QTest::qWait(250);
        QCOMPARE(bar->value(), bar->maximum());
    }

    void lateGrowthAndPreviewDemandFollowUserDirection()
    {
        TestLongListWidget list;
        list.setPrefetchScreens(1);
        list.resize(460, 320);
        list.setDefaultItemHeight(80);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        list.scrollToIndex(50, Mattermost::LongListWidget::Alignment::Top);
        settleEvents();
        auto* above = list.itemWidget(48);
        auto* below = list.itemWidget(55);
        QVERIFY(above && below);
        int requests = 0;
        auto* up = new Mattermost::WidgetPreviewRequests(*above);
        auto* down = new Mattermost::WidgetPreviewRequests(*below);
        up->enqueue([&] { requests |= 1; });
        down->enqueue([&] { requests |= 2; });
        settleEvents();
        QCOMPARE(requests, 0);

        auto scroll = [&](int pixels) {
            QWheelEvent event(QPointF(10, 10), QPointF(10, 10), QPoint(0, pixels), QPoint(),
                              Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
            QApplication::sendEvent(list.viewport(), &event);
            settleEvents();
        };
        scroll(20);
        QCOMPARE(requests, 1);
        QVERIFY(list.itemWidget(52));
        const int y = list.itemWidget(52)->y();
        list.setSyntheticHeight(50, 140);
        settleEvents();
        QCOMPARE(list.itemWidget(52)->y(), y);
        scroll(-20);
        QCOMPARE(requests, 3);
        const int top = list.itemWidget(50)->y();
        list.setSyntheticHeight(50, 190);
        settleEvents();
        QCOMPARE(list.itemWidget(50)->y(), top);
        QCOMPARE(list.itemWidget(52)->y(), y + 30);
    }

    void touchFlickStopsOnNavigation()
    {
        TestLongListWidget list;
        list.resize(460, 320);
        list.setDefaultItemHeight(80);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        list.scrollToEnd();
        settleEvents();
        auto* bar = list.verticalScrollBar();
        auto* scroller = QScroller::scroller(list.viewport());
        const int bottom = bar->value();
        scroller->handleInput(QScroller::InputPress, QPointF(100, 30), 100);
        scroller->handleInput(QScroller::InputMove, QPointF(100, 80), 130);
        scroller->handleInput(QScroller::InputMove, QPointF(100, 150), 160);
        scroller->handleInput(QScroller::InputRelease, QPointF(100, 200), 180);
        QTRY_VERIFY(bar->value() < bottom);
        list.scrollToEnd();
        QCOMPARE(scroller->state(), QScroller::Inactive);
        QCOMPARE(bar->value(), bar->maximum());
    }

    void pageKeysShareWheelMomentum()
    {
        struct AcceleratedList : TestLongListWidget {
            bool animateWheelSteps() const override { return true; }
        } list;
        list.resize(460, 320);
        list.setDefaultItemHeight(80);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        list.scrollToEnd();
        settleEvents();
        auto* bar = list.verticalScrollBar();
        const int bottom = bar->value();
        const int page = bar->pageStep();
        QVERIFY(page > 0 && bottom > 4 * page);

        const auto press = [&list](int key, bool repeat = false) {
            QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, QString(), repeat);
            QApplication::sendEvent(&list, &event);
        };

        press(Qt::Key_PageUp);
        QCOMPARE(bar->value(), bottom);
        QTRY_COMPARE(bar->value(), bottom - page);

        press(Qt::Key_PageUp);
        press(Qt::Key_PageUp, true);
        QWheelEvent wheel(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(list.viewport(), &wheel);
        QCOMPARE(bar->value(), bottom - page);
        QTRY_COMPARE(bar->value(), bottom - 3 * page - list.fontMetrics().lineSpacing() * QApplication::wheelScrollLines());

        // Reverse while an upward page is still in flight.
        press(Qt::Key_PageUp);
        const int reversal = bar->value();
        press(Qt::Key_PageDown);
        QTRY_COMPARE(bar->value(), reversal + page);
        QTest::qWait(250);
        QCOMPARE(bar->value(), reversal + page);

        list.setSmoothScrollingEnabled(false);
        press(Qt::Key_PageUp);
        QCOMPARE(bar->value(), reversal);
        list.scrollToEndAnimated();
        QCOMPARE(bar->value(), bar->maximum());
        list.setSmoothScrollingEnabled(true);

        // Explicit navigation supersedes all pending keyboard movement.
        press(Qt::Key_PageUp);
        list.scrollToEnd();
        QTest::qWait(250);
        QCOMPARE(bar->value(), bar->maximum());
        press(Qt::Key_PageDown);
        QTest::qWait(250);
        QCOMPARE(bar->value(), bar->maximum());
    }

    void semanticBottomAnchorDoesNotFollowNewReplies()
    {
        TestLongListWidget list;
        list.resize(460, 320);
        list.setDefaultItemHeight(80);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        list.scrollToEnd();
        settleEvents();

        qreal bottomFraction = 999;
        QVERIFY(list.captureSemanticAnchorFraction(
            99, Mattermost::LongListWidget::SemanticAnchorPoint::ItemBottom,
            bottomFraction));
        QVERIFY(qAbs(bottomFraction) < 0.04);

        QVERIFY(list.lockViewportToSemanticAnchor(
            99, Mattermost::LongListWidget::SemanticAnchorPoint::ItemBottom,
            bottomFraction, 0));
        list.setItemCount(101);
        list.setRangeAvailable(100, 100);
        settleEvents();

        qreal restoredFraction = 999;
        QVERIFY(list.captureSemanticAnchorFraction(
            99, Mattermost::LongListWidget::SemanticAnchorPoint::ItemBottom,
            restoredFraction));
        QVERIFY(qAbs(restoredFraction - bottomFraction) < 0.04);
        QVERIFY(!list.isAtEnd()); // New message is below the old bottom post.
    }

    void semanticCentreAnchorPreservesSignedOffsetWhenTallRowChanges()
    {
        TestLongListWidget list;
        list.resize(460, 320);
        list.setDefaultItemHeight(100);
        list.setFactoryHeight(10, 900);
        list.setItemCount(30);
        list.setRangeAvailable(0, 29);
        list.show();
        settleEvents();
        list.scrollToIndex(10, Mattermost::LongListWidget::Alignment::Top);
        settleEvents();
        list.verticalScrollBar()->setValue(
            list.verticalScrollBar()->value() + 650);
        settleEvents();

        qreal centerFraction = 999;
        QVERIFY(list.captureSemanticAnchorFraction(
            10, Mattermost::LongListWidget::SemanticAnchorPoint::ItemCenter,
            centerFraction));
        QVERIFY(centerFraction < 0); // The tall post's centre is above viewport centre.

        QVERIFY(list.lockViewportToSemanticAnchor(
            10, Mattermost::LongListWidget::SemanticAnchorPoint::ItemCenter,
            centerFraction, 0));
        list.setSyntheticHeight(10, 1100);
        settleEvents();

        qreal afterGrowth = 999;
        QVERIFY(list.captureSemanticAnchorFraction(
            10, Mattermost::LongListWidget::SemanticAnchorPoint::ItemCenter,
            afterGrowth));
        QVERIFY(qAbs(afterGrowth - centerFraction) < 0.04);
    }

    void uniformGeometryMapsMiddleToMiddle()
    {
        TestLongListWidget list;
        list.resize(480, 400);
        list.setDefaultItemHeight(100);
        list.setItemCount(10000);
        list.show();
        settleEvents();

        QScrollBar* bar = list.verticalScrollBar();
        bar->setValue(bar->maximum() / 2);
        settleEvents();

        const int center = list.indexAtViewportPosition(list.viewport()->height() / 2);
        QVERIFY2(qAbs(center - 5000) <= 3,
                 "A uniform 10k list must map the middle of the scrollbar near logical item 5000");
    }

    void singleRowReplacementKeepsOtherWidgetsAndStickyBottom()
    {
        TestLongListWidget list;
        list.resize(480, 120);
        list.setDefaultItemHeight(60);
        list.setItemCount(4);
        list.setRangeAvailable(0, 3);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        // Synthetic replacement geometry: the invariant is same-height
        // identity promotion, not any particular PostWidget pixel height.
        list.setSyntheticHeight(3, 68);
        settleEvents();

        QWidget* first = list.itemWidget(0);
        QWidget* second = list.itemWidget(1);
        QWidget* third = list.itemWidget(2);
        QWidget* replaced = list.itemWidget(3);
        QVERIFY(first);
        QVERIFY(second);
        QVERIFY(third);
        QVERIFY(replaced);
        QVERIFY(list.isAtEnd());

        list.replaceItem(3);
        settleEvents();

        QCOMPARE(list.itemWidget(0), first);
        QCOMPARE(list.itemWidget(1), second);
        QCOMPARE(list.itemWidget(2), third);
        QVERIFY(list.itemWidget(3));
        QVERIFY(list.itemWidget(3) != replaced);
        QVERIFY(list.isAtEnd());
        QVERIFY(list.updatesEnabledWhenDestroyed);
        QCOMPARE(list.destroyedHeight, 68);
        QCOMPARE(list.itemWidget(3)->height(), 68);
    }

    void transientReplacementHeightSettlesBeforeVisibleSwap()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setItemCount(3);
        list.setRangeAvailable(0, 2);
        list.show();
        list.scrollToEnd();
        settleEvents(12);

        QWidget* previous = list.itemWidget(2);
        QVERIFY(previous);
        QCOMPARE(previous->height(), 60);

        list.setDeferredFactoryHeight(2, 68, 60);
        list.replaceItem(2);

        // The transient 68px replacement is hidden; the old row remains the
        // materialized/visible identity until queued child layout settles.
        QCOMPARE(list.itemWidget(2), previous);
        QCOMPARE(previous->height(), 60);

        settleEvents(12);

        QVERIFY(list.itemWidget(2) != previous);
        QCOMPARE(list.itemWidget(2)->height(), 60);
        QCOMPARE(list.destroyedHeight, 60);
        QVERIFY(list.updatesEnabledWhenDestroyed);
        QVERIFY(list.isAtEnd());
    }

    void heightChangingReplacementDoesNotDisableViewportUpdates()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setItemCount(3);
        list.setRangeAvailable(0, 2);
        list.show();
        list.scrollToEnd();
        settleEvents(12);

        list.setSyntheticHeight(2, 68);
        settleEvents();
        QWidget* previous = list.itemWidget(2);
        QVERIFY(previous);

        // Return the old row to 60 while teaching the factory that the semantic
        // replacement is taller. This forces replaceItem() through its
        // height-changing path rather than the same-height fast path.
        list.setSyntheticHeight(2, 60);
        settleEvents();
        list.setFactoryHeight(2, 68);

        list.updatesEnabledWhenDestroyed = false;
        list.replaceItem(2);

        // A differing first measurement is staged off-screen. Once the same
        // 68px answer survives the settle turn it is committed as a real
        // geometry change, still without globally disabling viewport updates.
        QCOMPARE(list.itemWidget(2), previous);
        settleEvents(12);

        QVERIFY(list.itemWidget(2) != previous);
        QVERIFY(list.updatesEnabledWhenDestroyed);
        QCOMPARE(list.itemWidget(2)->height(), 68);
        QVERIFY(list.isAtEnd());
    }

    void explicitGeometryCommitIsImmediate()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setItemCount(3);
        list.setRangeAvailable(0, 2);
        list.show();
        list.scrollToEnd();
        settleEvents(12);

        QWidget* row = list.itemWidget(2);
        QVERIFY(row);
        QCOMPARE(row->height(), 60);

        list.setSyntheticHeight(2, 68);
        // setSyntheticHeight() queued the generic coalesced path. The explicit
        // semantic path must make the HeightIndex/physical row authoritative
        // immediately, before that timer gets an event-loop turn.
        list.commitItemGeometryNow(2);

        QCOMPARE(list.itemWidget(2)->height(), 68);
        QVERIFY(list.isAtEnd());
    }

    void itemVisibilityUsesSemanticEdges()
    {
        TestLongListWidget list;
        list.resize(480, 150);
        list.setDefaultItemHeight(100);
        list.setItemCount(3);
        list.setRangeAvailable(0, 2);
        list.show();
        settleEvents(12);

        using Visibility = Mattermost::LongListWidget::ItemVisibility;
        QCOMPARE(list.itemVisibility(0),
                 Visibility::Body | Visibility::Top | Visibility::Bottom);
        QCOMPARE(list.itemVisibility(1),
                 Visibility::Body | Visibility::Top);
        QCOMPARE(list.itemVisibility(2),
                 Mattermost::LongListWidget::ItemVisibilities());

        QVector<Mattermost::LongListWidget::VisibilityChangeReason> reasons;
        connect(&list, &Mattermost::LongListWidget::itemVisibilityChanged,
                &list,
                [&reasons](int,
                           Mattermost::LongListWidget::ItemVisibilities,
                           Mattermost::LongListWidget::VisibilityChangeReason reason) {
            reasons.push_back(reason);
        });

        list.scrollToIndex(1, Mattermost::LongListWidget::Alignment::Top);
        settleEvents(8);

        QCOMPARE(list.itemVisibility(0),
                 Mattermost::LongListWidget::ItemVisibilities());
        QCOMPARE(list.itemVisibility(1),
                 Visibility::Body | Visibility::Top | Visibility::Bottom);
        QCOMPARE(list.itemVisibility(2),
                 Visibility::Body | Visibility::Top);
        QVERIFY(std::find(reasons.cbegin(), reasons.cend(),
                          Mattermost::LongListWidget::VisibilityChangeReason::ProgrammaticScroll)
                != reasons.cend());
    }

    void pixelScrollInsideSameDemandDoesNotRetryMissingRange()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(200);
        list.setPrefetchScreens(0);
        list.setItemCount(20);
        list.setRangeAvailable(19, 19);
        list.show();

        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.scrollToEnd();
        settleEvents(12);
        QVERIFY(!requests.isEmpty());

        const QList<QVariant> request = requests.takeFirst();
        list.finishRangeRequest(request.at(0).toInt(), request.at(1).toInt());
        settleEvents(8);
        requests.clear();

        QScrollBar* bar = list.verticalScrollBar();
        QVERIFY(bar->value() > 0);
        bar->setValue(bar->value() - 1);
        settleEvents(8);

        QCOMPARE(requests.count(), 0);
    }

    void pendingRequestsTrackSynchronousCompletionAndReset()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setPrefetchScreens(0);
        QSignalSpy changes(&list, &Mattermost::LongListWidget::pendingRequestsChanged);
        const auto synchronous = connect(&list, &Mattermost::LongListWidget::rangeRequested, &list,
            [&](int first, int last, Mattermost::LongListWidget::RequestReason, quint64) {
                QVERIFY(list.hasPendingRequests());
                list.finishRangeRequest(first, last);
            });
        list.setItemCount(20);
        list.show();
        list.scrollToEnd();
        settleEvents(12);
        QVERIFY(!changes.isEmpty());
        QVERIFY(!list.hasPendingRequests());
        disconnect(synchronous);
        list.setItemCount(0);
        list.setItemCount(30);
        list.scrollToEnd();
        settleEvents(12);
        QVERIFY(list.hasPendingRequests());
        list.setItemCount(0);
        QVERIFY(!list.hasPendingRequests());
    }

    void noOpLayoutRequestDoesNotRetryMissingRange()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setPrefetchScreens(0);
        list.setItemCount(20);
        list.setRangeAvailable(16, 19);

        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);

        // The visible tail is resident, while the normal half-screen margin
        // reaches one or more missing rows immediately before it. Capture that
        // initial demand: a second no-op scrollToEnd() must not be relied on to
        // retry the same desired range.
        list.show();
        list.scrollToEnd();
        settleEvents(12);
        QVERIFY(!requests.isEmpty());
        const QList<QVariant> request = requests.takeFirst();
        list.finishRangeRequest(request.at(0).toInt(), request.at(1).toInt());
        settleEvents(8);
        requests.clear();

        QWidget* row = list.itemWidget(19);
        QVERIFY(row);
        QEvent layoutRequest(QEvent::LayoutRequest);
        for (int i = 0; i < 12; ++i) {
            QCoreApplication::sendEvent(row, &layoutRequest);
            settleEvents(2);
        }

        QCOMPARE(requests.count(), 0);
    }

    void hoverOverlayUsesPaletteHighlight()
    {
        TestLongListWidget list;
        QPalette colors = list.palette();
        colors.setColor(QPalette::Highlight, QColor(200, 100, 50));
        list.setPalette(colors);
        QCOMPARE(list.hoverHighlightOverlayColor(), QColor(200, 100, 50, 24));
    }

    void hoverPaintRespectsRowHeader()
    {
        struct List : TestLongListWidget {
            QRect hoverHighlightRect(const QWidget* row) const override
            {
                return row->geometry().adjusted(0, 12, 0, 0);
            }
            QColor hoverHighlightOverlayColor() const override { return Qt::red; }
        } list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setItemCount(2);
        list.setRangeAvailable(0, 1);
        list.setHoverHighlightEnabled(false);
        list.show();
        settleEvents();
        QWidget* row = list.itemWidget(1);
        QVERIFY(row);
        const auto render = [&] {
            QImage image(list.viewport()->size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            list.viewport()->render(&image);
            return image;
        };
        const QPoint header = row->pos() + QPoint(5, 11);
        const QPoint body = header + QPoint(0, 1);
        const auto before = render();
        list.setHoverHighlightEnabled(true);
        list.retainHoverHighlight(row);
        const auto after = render();
        QCOMPARE(after.pixelColor(header), before.pixelColor(header));
        QCOMPARE(after.pixelColor(body), QColor(Qt::red));
    }

    void hoverHighlightOverrideDoesNotChangePhysicalHoverState()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setItemCount(2);
        list.setRangeAvailable(0, 1);
        list.show();
        settleEvents();

        QWidget* first = list.itemWidget(0);
        QVERIFY(first);

        list.setHoverHighlightEnabled(false);
        list.setHoverHighlightEnabled(true);
        QSignalSpy hoverChanges(
            &list, &Mattermost::LongListWidget::hoveredItemChanged);

        sendEnterEvent(first);
        QCOMPARE(hoverChanges.count(), 1);

        list.retainHoverHighlight(first);
        QCOMPARE(list.retainedHoverHighlight(), first);

        QEvent leaveFirst(QEvent::Leave);
        QCoreApplication::sendEvent(first, &leaveFirst);

        // The physical hover signal still reports the leave, while the
        // presentation-only paint target survives for an overlay belonging to
        // the same row.
        QCOMPARE(hoverChanges.count(), 2);
        QCOMPARE(hoverChanges.at(1).at(0).toInt(), 0);
        QCOMPARE(hoverChanges.at(1).at(1).toInt(), -1);
        QCOMPARE(list.retainedHoverHighlight(), first);

        list.retainHoverHighlight(nullptr);
        QVERIFY(!list.retainedHoverHighlight());
    }

    void hoverStateFollowsLatestTopLevelItem()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setItemCount(2);
        list.setRangeAvailable(0, 1);
        list.show();
        settleEvents();

        QWidget* first = list.itemWidget(0);
        QWidget* second = list.itemWidget(1);
        QVERIFY(first);
        QVERIFY(second);

        // Qt's offscreen QPA keeps a virtual cursor at a fixed screen position
        // and Qt 6 can therefore deliver a real Enter while show() settles.
        // Start the synthetic ordering check from a known empty hover state.
        list.setHoverHighlightEnabled(false);
        list.setHoverHighlightEnabled(true);

        QSignalSpy hoverChanges(&list, &Mattermost::LongListWidget::hoveredItemChanged);

        sendEnterEvent(first);
        QCOMPARE(hoverChanges.count(), 1);
        QCOMPARE(hoverChanges.at(0).at(0).toInt(), -1);
        QCOMPARE(hoverChanges.at(0).at(1).toInt(), 0);

        // Entering the next row may be observed before the stale Leave from
        // the previous one. The newest Enter must own hover state.
        sendEnterEvent(second);
        QCOMPARE(hoverChanges.count(), 2);
        QCOMPARE(hoverChanges.at(1).at(0).toInt(), 0);
        QCOMPARE(hoverChanges.at(1).at(1).toInt(), 1);

        QEvent leaveFirst(QEvent::Leave);
        QCoreApplication::sendEvent(first, &leaveFirst);
        QCOMPARE(hoverChanges.count(), 2);

        QEvent leaveSecond(QEvent::Leave);
        QCoreApplication::sendEvent(second, &leaveSecond);
        QCOMPARE(hoverChanges.count(), 3);
        QCOMPARE(hoverChanges.at(2).at(0).toInt(), 1);
        QCOMPARE(hoverChanges.at(2).at(1).toInt(), -1);
    }

    void immediateTailPositionWinsQueuedInitialSync()
    {
        TestLongListWidget list;
        list.resize(480, 360);
        list.setDefaultItemHeight(60);
        list.setPrefetchScreens(0);
        list.show();

        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.setItemCount(1000);
        list.setRangeAvailable(999, 999);

        // Mirror ChatArea activation: source attachment queues initial sync,
        // then the owning surface establishes newest before returning to the
        // event loop.
        list.scrollToEnd();
        settleEvents(12);

        QVERIFY(!requests.isEmpty());
        for (const auto& request : requests) {
            QVERIFY2(request.at(0).toInt() > 900,
                     "Priming newest in the attachment turn must prevent an oldest-history request");
        }
        QVERIFY(list.visibleRange().contains(999));
    }

    void missingItemsRequestContiguousViewportDemand()
    {
        TestLongListWidget list;
        list.resize(480, 360);
        list.setDefaultItemHeight(90);
        // requestBlockSize is a random-seek window hint, not transport paging.
        // Ordinary viewport demand must therefore be allowed to exceed it.
        list.setRequestBlockSize(3);
        list.setItemCount(1000);
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.show();
        settleEvents();

        QCOMPARE(requests.count(), 1);
        const QList<QVariant> request = requests.takeFirst();
        const int requestedFirst = request.at(0).toInt();
        const int requestedLast = request.at(1).toInt();
        const auto visible = list.visibleRange();
        QVERIFY(visible.isValid());
        QVERIFY(requestedFirst <= visible.first);
        QVERIFY(requestedLast >= visible.last);
        QVERIFY2(requestedLast - requestedFirst + 1 > 3,
                 "Viewport demand must not be subdivided by the random-seek block size");
        QCOMPARE(list.materializedCount(), 0);
    }

    void measuredHeightChangesPrefetchDemand()
    {
        // The full height/viewport matrix is in LongListCoreTest. Exercise the
        // Widgets-specific path from initial estimates through real size hints
        // to the emitted request once, with a non-default measured height.
        constexpr int rowHeight = 60;
        constexpr int screenHeight = 300;
        constexpr int margin = 3;
        TestLongListWidget list;
        list.setFrameShape(QFrame::NoFrame);
        list.resize(480, screenHeight);
        list.setDefaultItemHeight(100); // deliberately differs from measured rows
        list.setItemCount(200);
        for (int i = 50; i < 200; ++i) list.setSyntheticHeight(i, rowHeight);
        list.setRangeAvailable(50, 199);
        list.show();
        list.scrollToIndex(50 + margin, Mattermost::LongListWidget::Alignment::Top);
        settleEvents(20);
        // Discard requests from initial measurement while the default height
        // still stood in for actual row heights.
        list.finishRangeRequest(0, 199);
        settleEvents();
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.scrollToIndex(50 + margin, Mattermost::LongListWidget::Alignment::Top);
        settleEvents(12);
        QCOMPARE(requests.count(), 0);
        list.scrollToIndex(49 + margin, Mattermost::LongListWidget::Alignment::Top);
        settleEvents(12);
        bool requestedGap = false;
        for (const auto& request : requests) {
            if (request.at(0).toInt() <= 49 && request.at(1).toInt() >= 49) requestedGap = true;
        }
        QVERIFY2(requestedGap, "Half a screen of measured rows must be kept ahead of the viewport");
    }

    void materializationIsBoundedWithoutPlaceholderRows()
    {
        TestLongListWidget list;
        list.resize(480, 420);
        list.setDefaultItemHeight(70);
        list.setMaterializationLimit(80);
        list.setItemCount(10000);
        list.setRangeAvailable(0, 9999);
        list.show();
        settleEvents();

        QScrollBar* bar = list.verticalScrollBar();
        bar->setValue(bar->maximum() / 2);
        settleEvents();

        QVERIFY(list.materializedCount() > 0);
        QVERIFY2(list.materializedCount() <= 80,
                 "LongListWidget must never need one QWidget per logical item");
        const auto visible = list.visibleRange();
        const auto concrete = list.materializedRange();
        QVERIFY(concrete.contains(visible.first));
        QVERIFY(concrete.contains(visible.last));
    }

    void visitedRowsStayMaterializedUntilBudgetIsReached()
    {
        TestLongListWidget list;
        list.resize(480, 180);
        list.setDefaultItemHeight(60);
        list.setMaterializationLimit(200);
        list.setItemCount(21);
        list.setRangeAvailable(0, 20);
        list.show();
        settleEvents();

        for (int index = 0; index < 21; ++index) {
            list.scrollToIndex(index, Mattermost::LongListWidget::Alignment::Center);
            settleEvents(4);
        }

        QCOMPARE(list.materializedCount(), 21);
    }

    void tinyThumbDragInsideResidentWindowDoesNotSnapToEnd()
    {
        TestLongListWidget list;
        list.resize(480, 240);
        list.setDefaultItemHeight(60);
        list.setMaterializationLimit(200);
        list.setSeekDebounceMs(0);
        list.setItemCount(21);
        list.setRangeAvailable(0, 20);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        QScrollBar* bar = list.verticalScrollBar();
        QVERIFY(bar->maximum() > 1);
        const int draggedValue = bar->maximum() - 1;

        bar->setSliderDown(true);
        bar->setValue(draggedValue);
        QVERIFY(QMetaObject::invokeMethod(bar, "sliderMoved",
                                          Qt::DirectConnection,
                                          Q_ARG(int, draggedValue)));
        settleEvents(12);

        QCOMPARE(bar->value(), draggedValue);
        const auto visible = list.visibleRange();
        QVERIFY(visible.isValid());
        for (int index = visible.first; index <= visible.last; ++index) {
            QVERIFY2(list.itemWidget(index) != nullptr,
                     "A fully available small chat must not expose an empty viewport during thumb drag");
        }
        bar->setSliderDown(false);
    }

    void resolvedSeekNearBoundaryMaterializesWholeViewport_data()
    {
        QTest::addColumn<int>("target");
        QTest::addColumn<int>("first");
        QTest::addColumn<int>("last");
        QTest::newRow("oldest") << 5 << 0 << 31;
        QTest::newRow("newest") << 720 << 700 << 731;
    }

    void resolvedSeekNearBoundaryMaterializesWholeViewport()
    {
        QFETCH(int, target);
        QFETCH(int, first);
        QFETCH(int, last);
        TestLongListWidget list;
        list.resize(480, 360);
        list.setDefaultItemHeight(40);
        list.setPrefetchScreens(0);
        list.setSeekDebounceMs(0);
        list.setItemCount(732);
        for (int i = first; i <= last; ++i) list.setSyntheticHeight(i, 14);
        list.show();
        settleEvents();
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        auto* bar = list.verticalScrollBar();
        const int value = bar->maximum() / 2;
        bar->setSliderDown(true);
        bar->setValue(value);
        QVERIFY(QMetaObject::invokeMethod(bar, "sliderMoved", Qt::DirectConnection, Q_ARG(int, value)));
        bar->setSliderDown(false);
        settleEvents();
        QVERIFY(!requests.isEmpty());
        const auto request = requests.last();
        const quint64 generation = request.at(3).toULongLong();
        QVERIFY(generation > 0);
        // A source resolves a cold seek at a boundary. The factory always
        // succeeds; there are no HTTP, eviction or delayed-availability races.
        list.setRangeAvailable(first, last);
        list.resolveSeekTarget(target, generation);
        list.finishRangeRequest(request.at(0).toInt(), request.at(1).toInt());
        settleEvents(20);
        const auto visible = list.visibleRange();
        QVERIFY(visible.isValid());
        for (int i = visible.first; i <= visible.last; ++i) {
            QVERIFY(list.isItemAvailable(i));
            QVERIFY2(list.itemWidget(i), qPrintable(QStringLiteral("Visible row %1 has no widget").arg(i)));
        }
    }

    void absoluteSliderMoveStartsSparseSeek()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(80);
        list.setRequestBlockSize(10);
        list.setSeekDebounceMs(0);
        list.setItemCount(10000);
        list.setRangeAvailable(0, 9);
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.show();
        settleEvents(12);

        QScrollBar* bar = list.verticalScrollBar();
        QVERIFY(bar->maximum() > 0);
        bar->setValue(0);
        settleEvents(12);
        QVERIFY2(list.itemWidget(0) != nullptr,
                 "The starting viewport must be resident before the absolute sparse jump");
        requests.clear();

        QVERIFY(!bar->isSliderDown());

        // QScrollBar uses exactly this path for an absolute groove click:
        // setSliderPosition() with tracking enabled emits actionTriggered(SliderMove)
        // before the handle is marked down, but it does not emit sliderMoved().
        bar->setSliderPosition(bar->maximum() / 2);
        settleEvents(12);

        bool sawSeek = false;
        for (int i = 0; i < requests.count(); ++i) {
            const QList<QVariant> request = requests.at(i);
            // Ordinary scroll requests always use generation 0. A positive
            // generation is the stable cross-Qt observable for a random seek;
            // Qt5 QSignalSpy cannot decode the scoped RequestReason enum here.
            if (request.at(3).toULongLong() > 0) {
                sawSeek = true;
                break;
            }
        }
        QVERIFY2(sawSeek,
                 "An absolute jump from resident data into a sparse region must start a seek without a slider drag or model wake-up");
    }


    void newerSparseSeekOwnsOverlappingPendingRange()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(80);
        list.setRequestBlockSize(10);
        list.setSeekDebounceMs(0);
        list.setItemCount(1000);
        list.setRangeAvailable(0, 9);
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.show();
        settleEvents(12);
        requests.clear();

        QScrollBar* bar = list.verticalScrollBar();
        const int firstValue = bar->maximum() / 2;
        bar->setSliderDown(true);
        bar->setValue(firstValue);
        QVERIFY(QMetaObject::invokeMethod(bar, "sliderMoved",
                                          Qt::DirectConnection,
                                          Q_ARG(int, firstValue)));
        bar->setSliderDown(false);
        settleEvents(12);

        quint64 firstGeneration = 0;
        for (int i = 0; i < requests.count(); ++i) {
            firstGeneration = std::max(firstGeneration,
                                       requests.at(i).at(3).toULongLong());
        }
        QVERIFY(firstGeneration > 0);

        // Leave generation 1 pending. The next target is only two rows away, so
        // its demand overlaps almost entirely with those old pending bits.
        requests.clear();
        const int secondValue = std::min(bar->maximum(), firstValue + 160);
        bar->setSliderDown(true);
        bar->setValue(secondValue);
        const int secondTarget = list.indexAtViewportPosition(
            list.viewport()->height() / 2);
        QVERIFY(QMetaObject::invokeMethod(bar, "sliderMoved",
                                          Qt::DirectConnection,
                                          Q_ARG(int, secondValue)));
        bar->setSliderDown(false);
        settleEvents(12);

        bool newGenerationOwnsTarget = false;
        for (int i = 0; i < requests.count(); ++i) {
            const QList<QVariant> request = requests.at(i);
            if (request.at(3).toULongLong() > firstGeneration
                && request.at(0).toInt() <= secondTarget
                && request.at(1).toInt() >= secondTarget) {
                newGenerationOwnsTarget = true;
                break;
            }
        }
        QVERIFY2(newGenerationOwnsTarget,
                 "A newer random seek must not inherit pending suppression from the previous generation");
    }

    void offTargetSeekProgressRetriggersDemand()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(80);
        list.setRequestBlockSize(10);
        list.setSeekDebounceMs(0);
        list.setItemCount(1000);
        list.setRangeAvailable(0, 9);
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.show();
        settleEvents(12);
        requests.clear();

        QScrollBar* bar = list.verticalScrollBar();
        const int value = bar->maximum() / 2;
        bar->setSliderDown(true);
        bar->setValue(value);
        const int target = list.indexAtViewportPosition(list.viewport()->height() / 2);
        QVERIFY(QMetaObject::invokeMethod(bar, "sliderMoved",
                                          Qt::DirectConnection,
                                          Q_ARG(int, value)));
        bar->setSliderDown(false);
        settleEvents(12);
        QVERIFY(requests.count() > 0);

        const QList<QVariant> firstRequest = requests.takeFirst();
        const quint64 generation = firstRequest.at(3).toULongLong();
        QVERIFY(generation > 0);
        requests.clear();

        // Mirror the trace: the source learned an authoritative island away from
        // the requested viewport while this seek range remained pending.
        const int offTargetFirst = std::min(990, target + 30);
        list.setRangeAvailable(offTargetFirst, offTargetFirst + 3);
        settleEvents(4);
        requests.clear();

        list.finishRangeRequest(firstRequest.at(0).toInt(),
                                firstRequest.at(1).toInt());
        settleEvents(12);

        bool retriedTarget = false;
        for (int i = 0; i < requests.count(); ++i) {
            const QList<QVariant> request = requests.at(i);
            if (request.at(3).toULongLong() == generation
                && request.at(0).toInt() <= target
                && request.at(1).toInt() >= target) {
                retriedTarget = true;
                break;
            }
        }
        QVERIFY2(retriedTarget,
                 "Off-target source progress must wake the still-missing seek viewport after request completion");
    }

    void unresolvedSeekViewportDoesNotPollWithoutProgress()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(80);
        list.setRequestBlockSize(10);
        list.setSeekDebounceMs(0);
        list.setItemCount(1000);
        list.setRangeAvailable(0, 9);
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.show();
        settleEvents(12);
        requests.clear();

        QScrollBar* bar = list.verticalScrollBar();
        const int value = bar->maximum() / 2;
        bar->setSliderDown(true);
        bar->setValue(value);
        QVERIFY(QMetaObject::invokeMethod(bar, "sliderMoved",
                                          Qt::DirectConnection,
                                          Q_ARG(int, value)));
        bar->setSliderDown(false);
        settleEvents(12);
        QVERIFY(requests.count() > 0);
        const QList<QVariant> request = requests.takeFirst();
        requests.clear();
        list.finishRangeRequest(request.at(0).toInt(), request.at(1).toInt());
        QTest::qWait(150);
        settleEvents(8);
        QCOMPARE(requests.count(), 0);
    }

    void ordinaryBlankViewportDoesNotPollWithoutProgress()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(80);
        list.setItemCount(1000);
        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.show();
        settleEvents(12);
        QVERIFY(requests.count() > 0);

        const QList<QVariant> request = requests.takeFirst();
        QCOMPARE(request.at(3).toULongLong(), quint64(0));
        requests.clear();
        list.finishRangeRequest(request.at(0).toInt(), request.at(1).toInt());
        QTest::qWait(150);
        settleEvents(8);
        QCOMPARE(requests.count(), 0);
    }

    void openingShortEstimatedListKeepsNewestVisibleAfterMaterialization()
    {
        // Recreate the presentation on each visit, as opening a cold/inactive
        // chat does. Its estimates fit, but the penultimate post does not.
        for (int visit = 0; visit < 2; ++visit) {
            TestLongListWidget list;
            list.resize(480, 320);
            list.setDefaultItemHeight(40);
            list.setItemCount(5);
            list.setDeferredFactoryHeight(3, 90, 5000);
            list.setRangeAvailable(0, 4);
            list.scrollToEnd();
            list.show();
            settleEvents(12);

            QVERIFY(list.isAtEnd());
            QVERIFY(list.itemWidget(4));
            QVERIFY(list.itemWidget(4)->geometry().top() >= 0);
            QVERIFY(list.itemWidget(4)->geometry().bottom() < list.viewport()->height());
        }
    }

    void endIntentSurvivesInitiallyUnscrollableGeometry()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(40);
        list.setItemCount(5);
        list.setRangeAvailable(0, 4);
        list.show();
        settleEvents();
        QCOMPARE(list.verticalScrollBar()->maximum(), 0);
        list.scrollToEnd();
        list.setSyntheticHeight(3, 5000);
        settleEvents(12);

        QVERIFY(list.verticalScrollBar()->maximum() > 0);
        QVERIFY(list.isAtEnd());
        QVERIFY(list.itemWidget(4));
        QVERIFY(list.itemWidget(4)->geometry().bottom() < list.viewport()->height());

        // Explicit navigation to the start supersedes the earlier end intent,
        // including while every row fits again.
        list.setSyntheticHeight(3, 40);
        settleEvents();
        QCOMPARE(list.verticalScrollBar()->maximum(), 0);
        list.scrollToIndex(0, Mattermost::LongListWidget::Alignment::Top);
        list.setSyntheticHeight(3, 5000);
        settleEvents(12);
        QCOMPARE(list.verticalScrollBar()->value(), 0);
        QVERIFY(!list.isAtEnd());
    }

    void stickyBottomSurvivesMeasurementAndTailGrowth()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(60);
        list.setItemCount(200);
        list.setRangeAvailable(0, 199);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        QCOMPARE(list.verticalScrollBar()->value(), list.verticalScrollBar()->maximum());
        QVERIFY(list.visibleRange().contains(199));

        const int growIndex = std::max(0, list.visibleRange().first);
        list.setSyntheticHeight(growIndex, 260);
        settleEvents(12);

        QCOMPARE(list.verticalScrollBar()->value(), list.verticalScrollBar()->maximum());
        QVERIFY2(list.visibleRange().contains(199),
                 "Late sizeHint changes must not detach a sticky-bottom viewport from the end");

        list.setItemCount(201);
        list.setRangeAvailable(200, 200);
        settleEvents(12);

        QCOMPARE(list.verticalScrollBar()->value(), list.verticalScrollBar()->maximum());
        QVERIFY2(list.visibleRange().contains(200),
                 "Appending a logical item must keep an already sticky viewport at the new end");

        list.setSyntheticHeight(201, 720);
        list.setItemCount(202);
        list.setRangeAvailable(201, 201);
        settleEvents(16);

        QWidget* tail = list.itemWidget(201);
        QVERIFY(tail != nullptr);
        QVERIFY(tail->height() > list.viewport()->height());
        QCOMPARE(list.verticalScrollBar()->value(), list.verticalScrollBar()->maximum());
        QVERIFY2(qAbs(tail->y() + tail->height() - list.viewport()->height()) <= 2,
                 "An oversized appended tail must keep its lower edge inside a sticky-bottom viewport");
    }

    void constrainedTailHeightKeepsStickyBottom()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(60);
        list.setItemCount(12);
        list.setRangeAvailable(0, 11);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        QVERIFY(list.verticalScrollBar()->maximum() > 0);
        QVERIFY(list.isAtEnd());
        auto* tail = list.itemWidget(11);
        QVERIFY(tail);
        QCOMPARE(tail->height(), 60);

        // A size hint can be smaller than the actual QWidget constraint.
        tail->setMinimumHeight(64);
        QCOMPARE(tail->sizeHint().height(), 60);
        list.itemsChanged(11, 11);
        list.setSyntheticHeight(10, 92);
        list.commitItemGeometryNow(10);
        settleEvents(12);

        QVERIFY(list.isAtEnd());
        QCOMPARE(tail->height(), 64);
        QCOMPARE(tail->y() + tail->height(), list.viewport()->height());
        auto* previous = list.itemWidget(10);
        QVERIFY(previous);
        QCOMPARE(previous->y() + previous->height(), tail->y());
    }

    void reentrantGeometryNotificationSurvivesMeasurement()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(60);
        list.setItemCount(12);
        list.setRangeAvailable(0, 11);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        auto* previous = static_cast<VariableRow*>(list.itemWidget(10));
        auto* tail = list.itemWidget(11);
        QVERIFY(previous && tail);
        QVERIFY(list.isAtEnd());

        // Reflow of one row may synchronously notify the list about another.
        previous->onNextResize = [&] {
            list.setSyntheticHeight(11, 96);
            list.commitItemGeometryNow(11);
        };
        list.setSyntheticHeight(10, 92);
        settleEvents(12);

        QVERIFY(list.isAtEnd());
        QCOMPARE(previous->height(), 92);
        QCOMPARE(tail->height(), 96);
        QCOMPARE(previous->y() + previous->height(), tail->y());
        QCOMPARE(tail->y() + tail->height(), list.viewport()->height());
    }

    void appendedTailCanPreserveVisibleContentBeforeExplicitFollow()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(60);
        list.setItemCount(20);
        list.setRangeAvailable(0, 19);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        const auto before = list.visibleRange();
        QVERIFY(before.contains(19));

        list.insertItems(
            20, 1,
            Mattermost::LongListWidget::InsertViewportPolicy::PreserveVisibleContent);
        list.setRangeAvailable(20, 20);
        settleEvents(8);

        QVERIFY(!list.isAtEnd());
        QVERIFY(!list.visibleRange().contains(20));

        list.scrollToEndAnimated(20);
        QTRY_VERIFY_WITH_TIMEOUT(list.isAtEnd(), 1000);
        QTRY_VERIFY_WITH_TIMEOUT(list.visibleRange().contains(20), 1000);
    }

    void leadingSpacerIsConsumedByPrepend()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(64);
        list.setItemCount(20);
        list.setRangeAvailable(0, 19);
        list.show();
        settleEvents();
        QWidget indicator(list.viewport());
        indicator.resize(80, 24);
        auto* bar = list.verticalScrollBar();
        bar->setValue(25);
        list.setLeadingSpacer(&indicator);
        QCOMPARE(bar->value(), 25);
        QVERIFY(indicator.isHidden());
        bar->setValue(bar->minimum());
        QVERIFY(indicator.isVisible());
        const int top = indicator.y();
        bar->setValue(-48);
        QCOMPARE(indicator.y(), top - 16);
        bar->setValue(0);
        QVERIFY(indicator.isHidden());
        list.setLeadingSpacer(nullptr);
        QCOMPARE(bar->minimum(), 0);
        list.setLeadingSpacer(&indicator);
        QCOMPARE(list.itemWidget(0)->y(), 64);
        list.insertItems(0, 3);
        QVERIFY(indicator.isHidden());
        QCOMPARE(bar->minimum(), 0);
        QCOMPARE(list.itemWidget(3)->y(), 64);
        list.setRangeAvailable(0, 2);
        settleEvents();
        QVERIFY(list.indexAtViewportPosition(0) < 3);
        QVERIFY(list.indexAtViewportPosition(0) >= 0);
    }

    void prependShiftsLogicalAnchorWithoutMovingContent()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(64);
        list.setItemCount(200);
        list.setRangeAvailable(0, 199);
        list.show();
        settleEvents();

        list.scrollToIndex(100, Mattermost::LongListWidget::Alignment::Top);
        settleEvents();
        const int before = list.indexAtViewportPosition(2);
        QCOMPARE(before, 100);

        list.insertItems(0, 10);
        list.setRangeAvailable(0, 9);
        settleEvents(12);

        const int after = list.indexAtViewportPosition(2);
        QCOMPARE(after, before + 10);
        QVERIFY2(list.materializedRange().contains(after),
                 "Prepending real items must shift the materialized logical window with its anchor");
    }

    void prependKeepsStickyBottomOnSameNewestItem()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(60);
        list.setItemCount(200);
        list.setRangeAvailable(0, 199);
        list.show();
        settleEvents();
        list.scrollToEnd();
        settleEvents();

        list.insertItems(0, 10);
        list.setRangeAvailable(0, 9);
        settleEvents(12);

        QCOMPARE(list.verticalScrollBar()->value(), list.verticalScrollBar()->maximum());
        QVERIFY2(list.visibleRange().contains(209),
                 "Discovering older items must not detach a sticky viewport from the same newest item");
    }

    void viewportLockPreservesAndRealignsPhysicalGeometry()
    {
        TestLongListWidget list;
        list.resize(480, 400);
        list.setDefaultItemHeight(60);
        list.setItemCount(300);
        list.setRangeAvailable(0, 299);
        list.show();
        settleEvents();

        QVERIFY(list.lockViewportToItem(150,
                                        Mattermost::LongListWidget::Alignment::Center,
                                        0));
        settleEvents(12);
        QWidget* locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        const int yBefore = locked->y();

        QVERIFY2(list.materializedRange().contains(149),
                 "The row immediately above a centered lock should be materialized for this test");
        list.setSyntheticHeight(149, 260);
        settleEvents(16);

        locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        QVERIFY2(qAbs(locked->y() - yBefore) <= 2,
                 "Reflow above a locked item must keep its viewport Y stable");

        list.setSyntheticHeight(150, 260);
        settleEvents(16);

        locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        const int expectedY = (list.viewport()->height() - locked->height()) / 2;
        QVERIFY2(qAbs(locked->y() - expectedY) <= 2,
                 "A navigation target that grows but still fits must be re-centred using its real height");

        list.setSyntheticHeight(150, 520);
        settleEvents(16);
        locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        QVERIFY2(qAbs(locked->y()) <= 2,
                 "A navigation target taller than the viewport must be aligned to the viewport top");
    }

    void oversizedNavigationTargetTopAlignsAfterMaterialization()
    {
        TestLongListWidget list;
        list.resize(480, 400);
        list.setDefaultItemHeight(60);
        list.setItemCount(300);
        list.setRangeAvailable(0, 299);
        list.setSyntheticHeight(150, 520);
        list.show();
        settleEvents();

        QVERIFY(list.lockViewportToItem(150,
                                        Mattermost::LongListWidget::Alignment::Center,
                                        0));
        settleEvents(16);

        QWidget* target = list.itemWidget(150);
        QVERIFY(target != nullptr);
        QVERIFY(target->height() > list.viewport()->height());
        QVERIFY2(qAbs(target->y()) <= 2,
                 "An oversized semantic target must expose its beginning instead of clipping both ends");
    }

    void centeredLastItemUsesNewestEdgeWhenItFits()
    {
        TestLongListWidget list;
        list.resize(480, 400);
        list.setDefaultItemHeight(60);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        settleEvents();

        QVERIFY(list.lockViewportToItem(99,
                                        Mattermost::LongListWidget::Alignment::Center,
                                        0));
        settleEvents(16);

        QWidget* target = list.itemWidget(99);
        QVERIFY(target != nullptr);
        QCOMPARE(list.verticalScrollBar()->value(), list.verticalScrollBar()->maximum());
        QVERIFY2(qAbs(target->y() + target->height() - list.viewport()->height()) <= 2,
                 "A fitting last target must clamp to the newest edge rather than leave blank space below");
    }

    void unavailableMeasuredItemResetsEstimateWithoutMovingLock()
    {
        TestLongListWidget list;
        list.resize(480, 400);
        list.setDefaultItemHeight(60);
        list.setItemCount(300);
        list.setRangeAvailable(0, 299);
        list.show();
        settleEvents();

        QVERIFY(list.lockViewportToItem(150,
                                        Mattermost::LongListWidget::Alignment::Center,
                                        0));
        settleEvents(12);
        QVERIFY(list.itemWidget(149) != nullptr);

        list.setSyntheticHeight(149, 260);
        settleEvents(16);
        QWidget* locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        const int yBefore = locked->y();
        const qint64 heightBefore = list.contentHeight();

        list.setRangeAvailable(149, 149, false);
        settleEvents(16);

        locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        QCOMPARE(list.contentHeight(), heightBefore - 200);
        QVERIFY2(qAbs(locked->y() - yBefore) <= 2,
                 "Dropping stale provisional geometry must preserve the active viewport lock");
    }

    void bodyAvailabilityDropRerequestsSameLogicalIdentity()
    {
        TestLongListWidget list;
        list.resize(480, 320);
        list.setDefaultItemHeight(60);
        list.setRequestBlockSize(10);
        list.setItemCount(100);
        list.setRangeAvailable(0, 99);
        list.show();
        settleEvents();

        list.scrollToIndex(55, Mattermost::LongListWidget::Alignment::Center);
        settleEvents(12);
        QVERIFY2(list.itemWidget(55) != nullptr,
                 "The target must be materialized before simulating body eviction");

        QSignalSpy requests(&list, &Mattermost::LongListWidget::rangeRequested);
        list.setRangeAvailable(55, 55, false);
        settleEvents(12);

        QVERIFY(!list.isItemAvailable(55));
        QCOMPARE(list.itemWidget(55), nullptr);

        bool requestedIdentity = false;
        for (int i = 0; i < requests.count(); ++i) {
            const QList<QVariant> request = requests.at(i);
            if (request.at(0).toInt() == 55 && request.at(1).toInt() == 55) {
                requestedIdentity = true;
                break;
            }
        }
        QVERIFY2(requestedIdentity,
                 "Dropping only a resident body must re-request that logical identity without artificial block expansion");

        // Rematerialization restores body availability only. No item-count or
        // structural mutation is needed for the same semantic source identity.
        list.setRangeAvailable(55, 55, true);
        settleEvents(12);
        QVERIFY(list.isItemAvailable(55));
        QVERIFY2(list.itemWidget(55) != nullptr,
                 "Restoring the body must materialize the same logical item again");
    }

    void viewportLockScalesRelativeYAcrossResize()
    {
        TestLongListWidget list;
        list.resize(480, 500);
        list.setDefaultItemHeight(60);
        list.setItemCount(300);
        list.setRangeAvailable(0, 299);
        list.show();
        settleEvents();

        QVERIFY(list.lockViewportToItem(150,
                                        Mattermost::LongListWidget::Alignment::Center,
                                        0));
        settleEvents(12);
        QWidget* locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        const int yBefore = locked->y();
        const int viewportBefore = list.viewport()->height();
        QVERIFY(viewportBefore > 0);

        list.resize(480, 260);
        settleEvents(16);

        locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        const int viewportAfter = list.viewport()->height();
        const int expectedY = qRound(static_cast<qreal>(yBefore)
            * static_cast<qreal>(viewportAfter) / static_cast<qreal>(viewportBefore));
        QVERIFY2(qAbs(locked->y() - expectedY) <= 2,
                 "A locked item's Y must scale with viewport height across resize");

        list.resize(480, 500);
        settleEvents(16);
        locked = list.itemWidget(150);
        QVERIFY(locked != nullptr);
        QVERIFY2(qAbs(locked->y() - yBefore) <= 2,
                 "Expanding the viewport again must restore the locked item's original relative Y");
    }

    void viewportLockRemapKeepsScreenPosition()
    {
        TestLongListWidget list;
        list.resize(480, 400);
        list.setDefaultItemHeight(60);
        list.setItemCount(300);
        list.setRangeAvailable(0, 299);
        list.show();
        settleEvents();

        QVERIFY(list.lockViewportToItem(120,
                                        Mattermost::LongListWidget::Alignment::Center,
                                        0));
        settleEvents(12);
        QWidget* oldTarget = list.itemWidget(120);
        QVERIFY(oldTarget != nullptr);
        const int yBefore = oldTarget->y();

        QVERIFY(list.remapViewportLockedItem(170));
        settleEvents(16);

        QWidget* newTarget = list.itemWidget(170);
        QVERIFY(newTarget != nullptr);
        QVERIFY2(qAbs(newTarget->y() - yBefore) <= 2,
                 "Authoritative logical remap must not recenter or otherwise move the locked target");
    }

    void lateGeometryCannotLeaveViewportWithoutMaterializedItems()
    {
        TestLongListWidget list;
        list.resize(520, 380);
        list.setDefaultItemHeight(96);
        list.setItemCount(10000);
        list.setRangeAvailable(9970, 9999);
        list.show();
        list.scrollToEnd();
        settleEvents();

        QVERIFY(list.materializedCount() > 0);
        QVERIFY(list.visibleRange().contains(9999));

        const QVector<int> indices = list.materializedIndices();
        for (int i = 0; i < indices.size(); ++i) {
            list.setSyntheticHeight(indices.at(i), 55 + (i % 5) * 37);
        }
        settleEvents(16);

        const auto visible = list.visibleRange();
        const auto concrete = list.materializedRange();
        QVERIFY2(visible.isValid(), "The viewport must remain mapped to logical items after reflow");
        QVERIFY2(concrete.isValid(), "Reflow must not evict the whole visible materialized window");
        QVERIFY(concrete.contains(visible.first));
        QVERIFY(concrete.contains(visible.last));
        QVERIFY(visible.contains(9999));
    }
};

QTEST_MAIN(LongListWidgetTest)

#include "LongListWidgetTest.moc"
