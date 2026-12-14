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
        splitter.setHandleWidth(1);
        splitter.resize(available + 1, 400);
        second.hide();
        splitter.show();
        QCoreApplication::processEvents();
        second.show();
        splitter.setSizes(threadPaneSizes(splitter.contentsRect().width() - splitter.handleWidth(),
                                         comfortable));
        QCOMPARE(splitter.sizes().at(0), expectedLeft);
        QCOMPARE(splitter.sizes().at(1), available - expectedLeft);

        // The opening policy is not a permanent constraint on manual sizing.
        splitter.setSizes({100, available - 100});
        QCOMPARE(splitter.sizes().at(0), 100);
    }

    void constrainedWidgetMinimumIsBestEffort()
    {
        QSplitter splitter(Qt::Horizontal);
        QWidget first;
        QWidget second;
        second.setMinimumWidth(280);
        splitter.addWidget(&first);
        splitter.addWidget(&second);
        splitter.setHandleWidth(1);
        splitter.resize(501, 400);
        splitter.show();
        splitter.setSizes(threadPaneSizes(500, 500));
        QCOMPARE(splitter.sizes().at(1), 280);
        QCOMPARE(splitter.sizes().at(0), 220);
    }
};

QTEST_MAIN(ThreadPaneWidthTest)
#include "ThreadPaneWidthTest.moc"
