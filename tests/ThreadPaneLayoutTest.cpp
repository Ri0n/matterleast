#include <QtTest/QtTest>

#include "navigation/ThreadPaneLayout.h"

using namespace Mattermost;

class ThreadPaneLayoutTest : public QObject
{
    Q_OBJECT

private slots:
    void openingUsesAvailableSpace_data()
    {
        QTest::addColumn<int>("windowWidth");
        QTest::addColumn<int>("contentWidth");
        QTest::addColumn<int>("channelWidth");
        QTest::addColumn<int>("comfortable");
        QTest::addColumn<int>("screenWidth");
        QTest::addColumn<int>("target");
        QTest::newRow("wide-channel-capped") << 1500 << 1200 << 1200 << 800 << 3000 << 2301;
        QTest::newRow("narrow-channel") << 700 << 400 << 400 << 800 << 1800 << 1101;
        QTest::newRow("dock-minimum") << 500 << 200 << 200 << 800 << 1800 << 781;
        QTest::newRow("bubble-smaller-than-minimum") << 900 << 600 << 600 << 200 << 1800 << 1181;
        QTest::newRow("grow-to-two-panes") << 900 << 600 << 600 << 800 << 1800 << 1501;
        QTest::newRow("collapsed-dock-handle") << 900 << 600 << 599 << 800 << 1800 << 1499;
        QTest::newRow("screen-limited") << 900 << 600 << 600 << 800 << 1100 << 1100;
        QTest::newRow("already-at-limit") << 1000 << 700 << 700 << 800 << 1000 << 1000;
        QTest::newRow("existing-oversized-window-fits-screen") << 1500 << 1200 << 1200 << 800 << 1000 << 1000;
    }

    void openingUsesAvailableSpace()
    {
        QFETCH(int, windowWidth);
        QFETCH(int, contentWidth);
        QFETCH(int, channelWidth);
        QFETCH(int, comfortable);
        QFETCH(int, screenWidth);
        QFETCH(int, target);
        QCOMPARE(threadWindowWidth(windowWidth, contentWidth, channelWidth, 1, 280,
                                   comfortable, screenWidth, true), target);
    }

    void tabReturnUsesActualDockWidth()
    {
        // The saved size can exceed both the channel and comfortable width.
        QCOMPARE(threadWindowWidth(700, 400, 400, 1, 280, 500, 1800, true, 650), 1351);
        QCOMPARE(threadWindowWidth(700, 400, 400, 1, 280, 500, 1100, true, 650), 1100);
        QCOMPARE(threadWindowWidth(1351, 1051, 400, 1, 280, 500, 1800, false, 650), 700);
    }

    void closingPreservesActualChannelPane()
    {
        // A symmetric open/close, and both directions of manual splitter drag.
        QCOMPARE(threadWindowWidth(1501, 1201, 600, 1, 280, 800, 1800, false), 900);
        QCOMPARE(threadWindowWidth(1501, 1201, 900, 1, 280, 800, 1800, false), 1200);
        QCOMPARE(threadWindowWidth(1501, 1201, 400, 1, 280, 800, 1800, false), 700);
        QCOMPARE(threadWindowWidth(1100, 800, 519, 1, 280, 800, 1100, false), 819);
        QCOMPARE(threadWindowWidth(800, 500, 500, 1, 280, 800, 1800, false), 800);
    }

    void automaticSplitPreservesChannelAndCapsThread()
    {
        QCOMPARE(preservedChannelPaneSizes(2000, 1200, 280, 800), (QList<int>{1200, 800}));
        QCOMPARE(preservedChannelPaneSizes(2200, 1200, 280, 800), (QList<int>{1400, 800}));
        QCOMPARE(preservedChannelPaneSizes(1600, 1200, 280, 800), (QList<int>{1200, 400}));
        QCOMPARE(preservedChannelPaneSizes(1300, 1200, 280, 800), (QList<int>{1020, 280}));
        QCOMPARE(preservedChannelPaneSizes(1000, 400, 280, 800), (QList<int>{600, 400}));
        QCOMPARE(preservedChannelPaneSizes(200, 400, 280, 800), (QList<int>{0, 200}));
    }

    void limitsGrowthWithoutMovingWindow()
    {
        const QRect leftScreen(-1600, 40, 1600, 900);
        QCOMPARE(availableThreadFrameWidth(-1500, leftScreen, true), 1500);
        QCOMPARE(availableThreadFrameWidth(-600, leftScreen, true), 600);
        QCOMPARE(availableThreadFrameWidth(-1700, leftScreen, true), 1600);
        QCOMPARE(availableThreadFrameWidth(0, leftScreen, true), 0);
        const QRect rightScreen(1920, 0, 1280, 720);
        QCOMPARE(availableThreadFrameWidth(2800, rightScreen, true), 400);
        // Wayland: the frame position is not global (often reported as zero).
        QCOMPARE(availableThreadFrameWidth(0, rightScreen, false), 1280);
        QCOMPARE(availableThreadFrameWidth(0, leftScreen, false), 1600);
        QCOMPARE(availableThreadFrameWidth(0, QRect(), false), 0);
        // An opening at the right edge may have no room to grow.
        QCOMPARE(threadWindowWidth(600, 400, 400, 1, 280, 800,
                                   availableThreadFrameWidth(-600, leftScreen, true), true), 600);
    }
};

QTEST_MAIN(ThreadPaneLayoutTest)
#include "ThreadPaneLayoutTest.moc"
