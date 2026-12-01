/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#include <QtTest>
#include <algorithm>
#include <climits>
#include <random>
#include <vector>

#include "long-list/LongListCore.h"

using namespace Mattermost;

class LongListCoreTest : public QObject
{
    Q_OBJECT
private slots:
    void emptyAndHugeExtent()
    {
        LongListCore core;
        QCOMPARE(core.totalHeight(), qint64(0));
        QCOMPARE(core.indexAtPixel(0), -1);
        QVERIFY(!core.visibleRange(0, 100).isValid());
        QVERIFY(!core.desiredRange(0, 100, 0).isValid());
        core.resize(100000, 100000);
        QCOMPARE(core.totalHeight(), qint64(10000000000LL));
        QCOMPARE(core.prefixHeight(50000), qint64(5000000000LL));
        QCOMPARE(core.indexAtPixel(qint64(INT_MAX) + 1), 21474);
        QCOMPARE(core.indexAtPixel(5000000000LL - 1), 49999);
        QCOMPARE(core.indexAtPixel(5000000000LL), 50000);
        QCOMPARE(core.indexAtPixel(-20), 0);
        QCOMPARE(core.indexAtPixel(core.totalHeight()), 99999);
        QCOMPARE(core.maximumOffset(200), qint64(9999999800LL));
        core.setValue(50000, 0);
        QCOMPARE(core.value(50000), 1);
        QCOMPARE(core.totalHeight(), qint64(9999900001LL));
        QCOMPARE(core.indexAtPixel(5000000001LL), 50001);
        core.resize(0, 1);
        QCOMPARE(core.totalHeight(), qint64(0));
        QCOMPARE(core.indexAtPixel(0), -1);
        core.insert(0, 2, -10);
        QCOMPARE(core.totalHeight(), qint64(2));
        core.remove(-1, 20);
        QCOMPARE(core.size(), 0);
    }

    void structuralMutationsMatchDenseOracle()
    {
        LongListCore core;
        std::vector<int> expected;
        std::mt19937 rng(0x6A12026u);
        const auto random = [&rng](int max) { return int(rng() % unsigned(max)); };
        for (int step = 0; step < 400; ++step) {
            const int oldCount = int(expected.size());
            const int first = random(oldCount + 1);
            const int count = random(20);
            const int height = random(500) - 10;
            switch (random(5)) {
            case 0:
                core.reset(count, height);
                expected.assign(count, std::max(1, height));
                break;
            case 1:
                {
                const int nextCount = count + random(60);
                core.resize(nextCount, height);
                expected.resize(nextCount, std::max(1, height));
                }
                break;
            case 2:
                core.insert(first, count, height);
                expected.insert(expected.begin() + first, count, std::max(1, height));
                break;
            case 3:
                core.remove(first, count);
                expected.erase(expected.begin() + first,
                    expected.begin() + std::min(oldCount, first + count));
                break;
            case 4:
                core.setValue(first, height);
                if (first < oldCount)
                    expected[first] = std::max(1, height);
                break;
            }
            QCOMPARE(core.size(), int(expected.size()));
            qint64 prefix = 0;
            QCOMPARE(core.prefixHeight(-1), qint64(0));
            for (int row = 0; row < core.size(); ++row) {
                QCOMPARE(core.prefixHeight(row), prefix);
                QCOMPARE(core.value(row), expected[row]);
                QCOMPARE(core.indexAtPixel(prefix), row);
                prefix += expected[row];
                QCOMPARE(core.indexAtPixel(prefix - 1), row);
            }
            QCOMPARE(core.totalHeight(), prefix);
            QCOMPARE(core.prefixHeight(core.size() + 5), prefix);
            QCOMPARE(core.indexAtPixel(prefix), core.size() - 1);
        }
    }

    void viewportRangesAndSeek()
    {
        LongListCore core;
        core.reset(8, 100);
        core.setValue(2, 300);
        const auto visible = core.visibleRange(100, 200);
        QCOMPARE(visible.first, 1);
        QCOMPARE(visible.last, 2);
        const auto desired = core.desiredRange(100, 200, 0);
        QCOMPARE(desired.first, 0);
        QCOMPARE(desired.last, 3);
        const auto seed = core.seekRange(7, 4, false, 0, 200, 0);
        QCOMPARE(seed.first, 4);
        QCOMPARE(seed.last, 7);
        const auto end = core.seekRange(7, 2, true, core.maximumOffset(300), 300, 0);
        QCOMPARE(end.first, 5);
        QCOMPARE(end.last, 7);
        QCOMPARE(core.logicalTarget(core.maximumOffset(300), 300), 6);
        const auto budget = core.clampToBudget({0, 7}, 4, 3);
        QCOMPARE(budget.first, 3);
        QCOMPARE(budget.last, 5);
        QVERIFY(!core.visibleRange(100, 0).isValid());
        using A = LongListCore::Alignment;
        QCOMPARE(core.alignedOffset(2, A::Center, 100, 200), qint64(200));
        QCOMPARE(core.alignedOffset(2, A::Bottom, 100, 200), qint64(300));
        QCOMPARE(core.alignedOffset(2, A::EnsureVisible, 100, 200), qint64(300));
        QCOMPARE(core.alignedOffset(4, A::Center, 100, 200), qint64(550));
        QCOMPARE(core.seekOffset(2, 200), qint64(250));
    }

    void anchorsSurviveStructuralAndHeightChanges()
    {
        LongListCore core;
        core.reset(8, 100);
        core.setValue(2, 300);
        auto anchor = core.captureAnchor(225, false);
        QCOMPARE(anchor.kind, LongListCore::ViewAnchor::Item);
        QCOMPARE(anchor.index, 2);
        QCOMPARE(anchor.offsetInsideItem, qint64(25));
        core.insert(0, 2, 40);
        anchor.index += 2;
        QCOMPARE(core.restoreAnchor(anchor, 225, 200), qint64(305));
        core.setValue(0, 80);
        QCOMPARE(core.restoreAnchor(anchor, 225, 200), qint64(345));
        core.remove(0, 2);
        anchor.index -= 2;
        QCOMPARE(core.restoreAnchor(anchor, 345, 200), qint64(225));

        const auto bottom = core.captureAnchor(core.maximumOffset(200), true);
        QCOMPARE(bottom.kind, LongListCore::ViewAnchor::Bottom);
        core.insert(core.size(), 1, 150);
        QCOMPARE(core.restoreAnchor(bottom, 800, 200), qint64(950));
        QCOMPARE(core.captureAnchor(949, false).kind, LongListCore::ViewAnchor::Item);

        using P = LongListCore::SemanticAnchorPoint;
        qreal fraction = 0;
        QVERIFY(core.captureSemanticAnchorFraction(2, P::ItemBottom, 350, 200, fraction));
        QCOMPARE(fraction, qreal(-0.25));
        core.setValue(2, 400);
        QCOMPARE(core.lockedOffset(2, 200, 0, true, P::ItemBottom, fraction), qint64(450));
        const auto topFraction = core.itemTopFraction(2, 250, 200);
        QCOMPARE(core.lockedOffset(2, 400, topFraction, false, P::ItemCenter, 0), qint64(300));
    }
};

QTEST_APPLESS_MAIN(LongListCoreTest)
#include "LongListCoreTest.moc"
