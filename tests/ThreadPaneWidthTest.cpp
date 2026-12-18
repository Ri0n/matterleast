#include <QtTest>
#include <QSplitter>
#include <QWidget>

#include "navigation/ThreadPaneLayout.h"

using namespace Mattermost;

class ThreadPaneWidthTest final : public QObject
{
    Q_OBJECT
private slots:
    void actualSpaceControlsSplit_data()
    {
        QTest::addColumn<int>("available");
        QTest::addColumn<int>("comfortable");
        QTest::addColumn<int>("expectedLeft");
        QTest::newRow("ample") << 1200 << 500 << 700;
        QTest::newRow("exact") << 1000 << 500 << 500;
        QTest::newRow("one-pixel-short") << 999 << 500 << 499;
        QTest::newRow("screen-limited") << 700 << 500 << 350;
        QTest::newRow("smaller-font") << 700 << 300 << 400;
    }

    void actualSpaceControlsSplit()
    {
        QFETCH(int, available);
        QFETCH(int, comfortable);
        QFETCH(int, expectedLeft);
        QSplitter splitter(Qt::Horizontal);
        QWidget first;
        QWidget second;
        splitter.addWidget(&first);
        splitter.addWidget(&second);
        // The plain QSplitter may reserve zero pixels for a one-pixel
        // handle on some styles. Use a conventional handle for this policy
        // test; ThinSplitter's actual one-pixel geometry is tested separately.
        splitter.setHandleWidth(4);
        splitter.resize(available + 4, 400);
        second.hide();
        splitter.show();
        QCoreApplication::processEvents();
        second.show();
        QCoreApplication::processEvents();
        QCOMPARE(splitter.sizes().at(0) + splitter.sizes().at(1), available);
        const auto desired = threadPaneSizes(available, comfortable);
        QCOMPARE(desired, (QList<int>{expectedLeft, available - expectedLeft}));
        splitter.setSizes(desired);
        QCOMPARE(splitter.sizes(), desired);

        // The opening policy is not a permanent constraint on manual sizing.
        splitter.setSizes({100, available - 100});
        QCOMPARE(splitter.sizes().at(0), 100);
    }

    void preserveChannelWidth_data()
    {
        QTest::addColumn<int>("available");
        QTest::addColumn<int>("channelWidth");
        QTest::addColumn<int>("expectedLeft");
        QTest::newRow("same-width") << 1200 << 600 << 700;
        QTest::newRow("wider-window") << 1400 << 600 << 900;
        QTest::newRow("limited-growth") << 950 << 600 << 600;
        QTest::newRow("minimum-dock") << 800 << 600 << 520;
        QTest::newRow("narrow-channel") << 400 << 200 << 120;
    }

    void preserveChannelWidth()
    {
        QFETCH(int, available);
        QFETCH(int, channelWidth);
        QFETCH(int, expectedLeft);
        QSplitter splitter(Qt::Horizontal);
        QWidget first;
        QWidget second;
        second.setMinimumWidth(280);
        splitter.addWidget(&first);
        splitter.addWidget(&second);
        splitter.setHandleWidth(4);
        splitter.resize(available + 4, 400);
        splitter.show();
        QCoreApplication::processEvents();
        const auto desired = preservedChannelPaneSizes(available, channelWidth, second.minimumWidth(), 500);
        QCOMPARE(desired, (QList<int>{expectedLeft, available - expectedLeft}));
        splitter.setSizes(desired);
        QCOMPARE(splitter.sizes(), desired);
    }

    void constrainedWidgetMinimumIsBestEffort()
    {
        QSplitter splitter(Qt::Horizontal);
        QWidget first;
        QWidget second;
        second.setMinimumWidth(280);
        splitter.addWidget(&first);
        splitter.addWidget(&second);
        splitter.setHandleWidth(4);
        splitter.resize(504, 400);
        splitter.show();
        splitter.setSizes(threadPaneSizes(500, 500));
        QCOMPARE(splitter.sizes().at(1), 280);
        QCOMPARE(splitter.sizes().at(0), 220);
    }
};

QTEST_MAIN(ThreadPaneWidthTest)
#include "ThreadPaneWidthTest.moc"
