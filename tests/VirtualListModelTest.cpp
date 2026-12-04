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
    int logicalCount() const override { return int(keys.size()); }
    int logicalIndex(const QString& key) const override { return int(keys.indexOf(key)); }
    void refresh() override {
        QVector<Row> rows;
        const auto range = desiredRange();
        if (range.isValid()) {
            for (int i = range.first; i <= range.last; ++i)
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
    void genericProjectionPreservesResidentIdentity()
    {
        TestList model(1000);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setViewport(0, 400, 300);
        model.setViewport(500 * 82, 400, 300);
        QTRY_VERIFY(model.rowCount() > 0);
        QVERIFY(model.rowCount() < 96);
        QModelIndex selected;
        for (int i = 0; i < model.rowCount(); ++i)
            if (model.index(i, 0).data(VirtualListModel::KeyRole).toString() == QStringLiteral("500"))
                selected = model.index(i, 0);
        QVERIFY(selected.isValid());
        QPersistentModelIndex persistent(selected);
        model.prepend();
        QTRY_COMPARE(model.viewportOffset(), qreal(501 * 82));
        QTRY_COMPARE(persistent.data(VirtualListModel::TopRole).toReal(), qreal(501 * 82));
        model.rename(501, QStringLiteral("confirmed"));
        QCOMPARE(persistent.data(VirtualListModel::KeyRole).toString(), QStringLiteral("confirmed"));
        model.measure(QStringLiteral("confirmed"), 100, 300);
        QTRY_COMPARE(model.extent(), qreal(1001 * 82 + 18));
        QVERIFY(persistent.isValid());
    }
};
QTEST_GUILESS_MAIN(VirtualListModelTest)
#include "VirtualListModelTest.moc"
