#include <QtTest/QtTest>
#include <QSplitter>
#include <QWidget>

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
        QTest::addColumn<int>("screenWidth");
        QTest::addColumn<int>("target");
        QTest::newRow("already-wide") << 1500 << 1200 << 1800 << 1500;
        QTest::newRow("exact-fit") << 1301 << 1001 << 1800 << 1301;
        QTest::newRow("grow-to-two-panes") << 900 << 600 << 1800 << 1301;
        QTest::newRow("screen-limited") << 900 << 600 << 1100 << 1100;
        QTest::newRow("already-at-limit") << 1000 << 700 << 1000 << 1000;
        QTest::newRow("never-shrink-on-open") << 1500 << 1200 << 1000 << 1500;
    }

    void openingUsesAvailableSpace()
    {
        QFETCH(int, windowWidth);
        QFETCH(int, contentWidth);
        QFETCH(int, screenWidth);
        QFETCH(int, target);
        QCOMPARE(threadWindowWidth(windowWidth, contentWidth, 500, 1, screenWidth, true), target);
    }

    void closingShrinksToOneComfortablePane()
    {
        QCOMPARE(threadWindowWidth(1500, 1200, 500, 1, 1800, false), 800);
        QCOMPARE(threadWindowWidth(800, 500, 500, 1, 1800, false), 800);
        QCOMPARE(threadWindowWidth(700, 400, 500, 1, 1800, false), 700);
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
