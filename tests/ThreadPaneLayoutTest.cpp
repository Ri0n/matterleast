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
        QTest::addColumn<int>("screenWidth");
        QTest::addColumn<int>("target");
        // The current channel, not a configured reading width, is the target.
        QTest::newRow("wide-channel") << 1500 << 1200 << 1200 << 3000 << 2701;
        QTest::newRow("narrow-channel") << 700 << 400 << 400 << 1800 << 1101;
        QTest::newRow("dock-minimum") << 500 << 200 << 200 << 1800 << 781;
        QTest::newRow("grow-to-two-panes") << 900 << 600 << 600 << 1800 << 1501;
        QTest::newRow("collapsed-dock-handle") << 900 << 600 << 599 << 1800 << 1499;
        QTest::newRow("screen-limited") << 900 << 600 << 600 << 1100 << 1100;
        QTest::newRow("already-at-limit") << 1000 << 700 << 700 << 1000 << 1000;
        QTest::newRow("never-shrink-on-open") << 1500 << 1200 << 1200 << 1000 << 1500;
    }

    void openingUsesAvailableSpace()
    {
        QFETCH(int, windowWidth);
        QFETCH(int, contentWidth);
        QFETCH(int, channelWidth);
        QFETCH(int, screenWidth);
        QFETCH(int, target);
        QCOMPARE(threadWindowWidth(windowWidth, contentWidth, channelWidth, 1, 280, screenWidth, true), target);
    }

    void closingPreservesActualChannelPane()
    {
        // A symmetric open/close, and both directions of manual splitter drag.
        QCOMPARE(threadWindowWidth(1501, 1201, 600, 1, 280, 1800, false), 900);
        QCOMPARE(threadWindowWidth(1501, 1201, 900, 1, 280, 1800, false), 1200);
        QCOMPARE(threadWindowWidth(1501, 1201, 400, 1, 280, 1800, false), 700);
        QCOMPARE(threadWindowWidth(1100, 800, 519, 1, 280, 1100, false), 819);
        QCOMPARE(threadWindowWidth(800, 500, 500, 1, 280, 1800, false), 800);
    }

    void fitsCurrentMonitorIncludingNegativeOrigin()
    {
        const QRect available(-1600, 40, 1600, 900);
        QCOMPARE(fittedThreadFrameLeft(-1500, 1000, available), -1500);
        QCOMPARE(fittedThreadFrameLeft(-600, 1000, available), -1000);
        QCOMPARE(fittedThreadFrameLeft(-1700, 1000, available), -1600);
        QCOMPARE(fittedThreadFrameLeft(-600, 1800, available), -600);
        const QRect rightScreen(1920, 0, 1280, 720);
        QCOMPARE(fittedThreadFrameLeft(2800, 900, rightScreen), 2300);
    }
};

QTEST_MAIN(ThreadPaneLayoutTest)
#include "ThreadPaneLayoutTest.moc"
