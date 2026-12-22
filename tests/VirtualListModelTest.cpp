// SPDX-License-Identifier: MIT
#include <QtTest>
#include <QAbstractItemModelTester>
#include "long-list/VirtualListModel.h"
using namespace Mattermost;

namespace {
class TestList final : public VirtualListModel {
public:
    explicit TestList(int count) {
        for (int i = 0; i < count; ++i)
            keys.append(QString::number(i));
        resetGeometry();
    }
    QStringList keys;
    int refreshCount = 0;
    int logicalCount() const override { return int(keys.size()); }
    int logicalIndex(const QString& key) const override { return int(keys.indexOf(key)); }
    void refresh(Refresh) override {
        ++refreshCount;
        QVector<Row> rows;
        const auto range = desiredRange();
        if (range.isValid()) {
            for (int i : materializationIndices(range))
                rows.append({keys.at(i), _geometry.prefixHeight(i), {{"value", keys.at(i)}}});
        }
        reconcile(rows);
    }
    void prepend() {
        keys.prepend(QStringLiteral("new"));
        insertGeometry(0, 1);
    }
    void rename(int position, const QString& replacement) {
        const auto old = keys.at(position);
        keys[position] = replacement;
        promoteRow(old, replacement, {{"value", replacement}});
    }
};
}

class VirtualListModelTest final : public QObject {
    Q_OBJECT
private slots:
    void thumbSeekRecentersAcrossResizeAndPrepend()
    {
        TestList model(1000);
        model.setViewport(0, 400, 300);
        model.beginThumbDrag();
        model.setViewport(500 * 82, 400, 300);
        model.endThumbDrag(500 * 82);
        QTRY_VERIFY(model.rowCount() > 0);
        const auto before = model.viewportOffset();
        model.prepend();
        QCOMPARE(model.viewportOffset(), before + 82);
        model.setViewport(model.viewportOffset(), 500, 300);
        QCOMPARE(model.viewportOffset(), before + 82 - 50);
        model.cancelSeek();
        QVERIFY(!model.thumbDragging());
    }

    void keepsResidentRowsAndDoesNotRebuildOnPixelMotion()
    {
        TestList model(1000);
        model.setViewport(0, 400, 300);
        model.setViewport(200 * 82, 400, 300);
        QTRY_VERIFY(model.rowCount() > 0);
        QPersistentModelIndex first(model.index(0, 0));
        const int oldRefreshCount = model.refreshCount;
        model.setViewport(200 * 82 + 1, 400, 300);
        QCoreApplication::processEvents();
        QCOMPARE(model.refreshCount, oldRefreshCount);
        model.setViewport(230 * 82, 400, 300);
        QTRY_VERIFY(model.refreshCount > oldRefreshCount);
        QVERIFY(first.isValid());
        QVERIFY(model.rowCount() <= 96);
        // A remote jump alone need not exhaust the budget. Visit enough
        // disjoint windows to force the same farthest-first eviction as Widgets.
        for (int index = 600; index <= 900; index += 30) {
            const auto before = model.refreshCount;
            model.setViewport(index * 82, 400, 300);
            QTRY_VERIFY(model.refreshCount > before);
            QVERIFY(model.rowCount() <= 96);
        }
        QVERIFY(!first.isValid());
        QVERIFY(model.rowCount() <= 96);
    }

    void batchedMeasurementsAndStaleDelegateRevisions()
    {
        TestList model(1000);
        model.setViewport(0, 400, 300);
        model.setViewport(500 * 82, 400, 300);
        QTRY_VERIFY(model.rowCount() > 1);
        const auto first = model.index(0, 0);
        const auto second = model.index(1, 0);
        const auto firstKey = first.data(VirtualListModel::KeyRole).toString();
        const auto secondKey = second.data(VirtualListModel::KeyRole).toString();
        const auto firstRevision = first.data(VirtualListModel::RevisionRole).toString();
        const auto secondRevision = second.data(VirtualListModel::RevisionRole).toString();
        QVERIFY(!firstRevision.isEmpty());
        QSignalSpy geometry(&model, &VirtualListModel::extentChanged);
        model.queueMeasurement(firstKey, firstRevision, 100, 300);
        model.queueMeasurement(secondKey, secondRevision, 120, 300);
        QTRY_COMPARE(model.extent(), qreal(1000 * 82 + 18 + 38));
        QCOMPARE(geometry.size(), 1);
        // Same-height reports must not publish geometry or wake demand.
        model.queueMeasurement(firstKey, firstRevision, 100, 300);
        QCoreApplication::processEvents();
        QCOMPARE(geometry.size(), 1);
        model.queueMeasurement(firstKey, firstRevision, 900, 300);
        model.rename(firstKey.toInt(), QStringLiteral("confirmed"));
        QCoreApplication::processEvents();
        QCOMPARE(model.extent(), qreal(1000 * 82 + 18 + 38));
        QVERIFY(first.data(VirtualListModel::RevisionRole).toString() != firstRevision);
        // Reusing the current key with an old revision must also be ignored.
        model.queueMeasurement(QStringLiteral("confirmed"), firstRevision, 900, 300);
        QCoreApplication::processEvents();
        QCOMPARE(model.extent(), qreal(1000 * 82 + 18 + 38));
    }

    void estimatedHeightPreservesMeasurementsAndTail()
    {
        TestList model(1000);
        model.setViewport(0, 400, 300);
        QTRY_VERIFY(model.rowCount() > 0);
        model.measure(QStringLiteral("999"), 210, 300);
        QCOMPARE(model.extent(), qreal(999 * 82 + 210));
        model.setEstimatedItemHeight(140);
        QCOMPARE(model.extent(), qreal(999 * 140 + 210));
        QCOMPARE(model.viewportOffset(), model.extent() - 400);
        QVERIFY(model.atTail());
        model.prepend();
        QCOMPARE(model.extent(), qreal(1000 * 140 + 210));
        QCOMPARE(model.viewportOffset(), model.extent() - 400);
    }

    void onePixelAboveEndIsNotSticky()
    {
        TestList model(1000);
        model.setViewport(0, 400, 300);
        model.setViewport(model.extent() - 401, 400, 300);
        QVERIFY(!model.atTail());
        QTRY_VERIFY(model.rowCount() > 0);
        model.prepend();
        QCOMPARE(model.viewportOffset(), model.extent() - 401);
        QVERIFY(!model.atTail());
        model.setViewport(model.extent() - 400, 400, 300);
        QVERIFY(model.atTail());
        model.prepend();
        QCOMPARE(model.viewportOffset(), model.extent() - 400);
    }

    void genericProjectionPreservesResidentIdentity()
    {
        TestList model(1000);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy inserted(&model, &VirtualListModel::rowsInserted);
        model.setViewport(0, 400, 300);
        model.setViewport(500 * 82, 400, 300);
        QTRY_VERIFY(model.rowCount() > 0);
        QVERIFY(model.rowCount() < 96);
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(inserted.first().at(1).toInt(), 0);
        QCOMPARE(inserted.first().at(2).toInt(), model.rowCount() - 1);
        QModelIndex selected;
        for (int i = 0; i < model.rowCount(); ++i)
            if (model.index(i, 0).data(VirtualListModel::KeyRole).toString() == QStringLiteral("500"))
                selected = model.index(i, 0);
        QVERIFY(selected.isValid());
        QPersistentModelIndex persistent(selected);
        QSignalSpy offsets(&model, &VirtualListModel::offsetRequested);
        model.prepend();
        // Geometry publication must already contain the corrected resident
        // position, not leave the delegate at the old top until refresh().
        QCOMPARE(model.viewportOffset(), qreal(501 * 82));
        QCOMPARE(persistent.data(VirtualListModel::TopRole).toReal(), qreal(501 * 82));
        QCOMPARE(offsets.size(), 1);
        QCOMPARE(offsets.first().at(0).toReal(), qreal(501 * 82));
        QVERIFY(offsets.first().at(1).toBool());
        QCOMPARE(offsets.first().at(2).toReal(), qreal(82));
        model.rename(501, QStringLiteral("confirmed"));
        QCOMPARE(persistent.data(VirtualListModel::KeyRole).toString(), QStringLiteral("confirmed"));
        model.measure(QStringLiteral("confirmed"), 100, 300);
        QTRY_COMPARE(model.extent(), qreal(1001 * 82 + 18));
        QVERIFY(persistent.isValid());
    }
};
QTEST_GUILESS_MAIN(VirtualListModelTest)
#include "VirtualListModelTest.moc"
