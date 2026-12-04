// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "VirtualListModel.h"
#include <QTimer>
#include <QSet>
#include <QtMath>
#include <algorithm>

namespace Mattermost {

VirtualListModel::VirtualListModel(QObject* parent) : QAbstractListModel(parent) {}

int VirtualListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(_rows.size());
}


QVariant VirtualListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= _rows.size())
        return {};
    const auto& row = _rows.at(index.row());
    switch (role) {
    case KeyRole: return row.key;
    case TopRole: return qreal(row.top);
    case PayloadRole: return row.payload;
    default: return {};
    }
}


QHash<int, QByteArray> VirtualListModel::roleNames() const
{
    return {{KeyRole, "rowKey"}, {TopRole, "rowTop"}, {PayloadRole, "rowData"}};
}


void VirtualListModel::resetGeometry()
{
    _geometry.reset(logicalCount(), EstimatedHeight);
}


bool VirtualListModel::atEnd() const
{
    return _tail;
}


void VirtualListModel::remapGeometry()
{
    auto anchor = _geometry.captureAnchor(_offset, atEnd());
    QString identity;
    qint64 within = 0;
    if (!atEnd()) {
        // Retained rows may be disconnected from the visible window. Only
        // anchor to an actual resident occurrence intersecting its top edge.
        const int index = _geometry.indexAtPixel(_offset);
        if (index >= 0) {
            const auto top = _geometry.prefixHeight(index);
            for (const auto& row : _rows) {
                if (row.top == top) {
                    identity = row.key;
                    within = _offset - top;
                    break;
                }
                if (row.top > top)
                    break;
            }
        }
    }
    // The source has already published its final coordinates. Preserve the
    // semantic anchor and the measurements of surviving materialized rows.
    QVector<QPair<QString, int>> measured;
    for (const auto& row : _rows) {
        const int oldIndex = _geometry.indexAtPixel(row.top);
        if (oldIndex >= 0 && _geometry.isMeasured(oldIndex))
            measured.append({row.key, _geometry.value(oldIndex)});
    }
    resetGeometry();
    if (_geometry.size()) {
        for (const auto& entry : measured) {
            const int index = logicalIndex(entry.first);
            if (index >= 0)
                _geometry.measureHeight(index, entry.second);
        }
        if (!identity.isEmpty()) {
            const int index = logicalIndex(identity);
            if (index >= 0) {
                anchor.kind = LongListCore::ViewAnchor::Item;
                anchor.index = index;
                anchor.offsetInsideItem = within;
            }
        }
    }
    if (!restoreSpecialAnchor())
        publishGeometry(anchor);
}


void VirtualListModel::publishGeometry(const LongListCore::ViewAnchor& anchor)
{
    if (_tail)
        _offset = _geometry.maximumOffset(_height);
    else
        _offset = qBound<qint64>(0, _geometry.restoreAnchor(anchor, _offset, _height),
                                 _geometry.maximumOffset(_height));
    _adjusting = true;
    emit extentChanged();
    emit edgeChanged();
    emit offsetRequested(qreal(_offset));
    _adjusting = false;
    scheduleRefresh();
}


void VirtualListModel::setViewport(qreal offset, qreal height, qreal width)
{
    if (_adjusting || !qIsFinite(offset) || !qIsFinite(height) || !qIsFinite(width))
        return;
    const int nextHeight = qMax(0, qRound(height));
    const int nextWidth = qMax(0, qRound(width));
    const auto anchor = _geometry.captureAnchor(_offset, atEnd());
    const bool resized = nextHeight != _height || nextWidth != _width;
    if (resized) {
        if (nextWidth != _width) {
            _residentMeasurements.clear();
            resetGeometry();
        }
        _height = nextHeight;
        _width = nextWidth;
        _geometry.invalidateViewportSync();
        if (!restoreSpecialAnchor())
            publishGeometry(anchor);
        return;
    }
    const auto previousRange = desiredRange();
    const auto maximum = _geometry.maximumOffset(_height);
    _offset = qBound<qint64>(0, qRound64(offset), maximum);
    // Match the desktop's exact bottom intent. A fitting list cannot
    // infer a new sticky-end intent merely from its zero scroll range.
    const bool nextTail = maximum > 0 ? offset >= qreal(maximum) : _tail;
    if (_tail != nextTail) {
        _tail = nextTail;
        emit edgeChanged();
    }
    // Moving within the same logical buffer does not rebuild payload maps.
    // Source changes and geometry transactions schedule their own refresh.
    if (previousRange != desiredRange())
        scheduleRefresh();
}


void VirtualListModel::measure(const QString& key, qreal height, qreal width)
{
    if (!qIsFinite(height) || !qIsFinite(width) || height <= 0 || qRound(width) != _width)
        return;
    const int index = logicalIndex(key);
    if (index < 0 || index >= _geometry.size() || std::none_of(_rows.cbegin(), _rows.cend(),
            [&key](const Row& row) { return row.key == key; }))
        return;
    const int measured = qCeil(qBound<qreal>(1, height, 1000000));
    const bool changed = _residentMeasurements.value(key, 0) != measured;
    _residentMeasurements.insert(key, measured);
    const auto anchor = _geometry.captureAnchor(_offset, atEnd());
    if (_geometry.measureHeight(index, measured))
        publishGeometry(anchor);
    measurementUpdated(key);
    if (changed)
        emit residentMeasurementChanged();
}


LongListCore::Range VirtualListModel::desiredRange() const
{
    const auto desired = _geometry.desiredRange(_offset, _height, 1);
    return _geometry.planSync(desired, DelegateBudget).desired;
}


QVector<int> VirtualListModel::materializationIndices(const LongListCore::Range& desired) const
{
    if (!desired.isValid())
        return {};
    QSet<int> indices;
    for (int index = desired.first; index <= desired.last; ++index)
        indices.insert(index);
    for (const auto& row : _rows) {
        const int index = logicalIndex(row.key);
        if (index >= 0 && index < _geometry.size())
            indices.insert(index);
    }
    QVector<int> ordered;
    ordered.reserve(indices.size());
    for (int index : indices)
        ordered.append(index);
    std::sort(ordered.begin(), ordered.end());
    for (int index : LongListCore::evictionPlan(ordered, desired, desired.center(), DelegateBudget))
        indices.remove(index);
    ordered.erase(std::remove_if(ordered.begin(), ordered.end(),
        [&indices](int index) { return !indices.contains(index); }), ordered.end());
    return ordered;
}

void VirtualListModel::scheduleRefresh()
{
    if (_refreshScheduled)
        return;
    _refreshScheduled = true;
    QTimer::singleShot(0, this, [this] {
        _refreshScheduled = false;
        refresh();
    });
}


void VirtualListModel::reconcile(const QVector<Row>& next)
{
    QSet<QString> wanted;
    for (const auto& row : next)
        wanted.insert(row.key);
    for (int i = int(_rows.size()) - 1; i >= 0; --i) {
        if (wanted.contains(_rows.at(i).key))
            continue;
        _residentMeasurements.remove(_rows.at(i).key);
        beginRemoveRows({}, i, i);
        _rows.removeAt(i);
        endRemoveRows();
    }
    for (int i = 0; i < next.size(); ++i) {
        const auto& row = next.at(i);
        int old = i;
        while (old < _rows.size() && _rows.at(old).key != row.key)
            ++old;
        if (old == _rows.size()) {
            beginInsertRows({}, i, i);
            _rows.insert(i, row);
            endInsertRows();
            continue;
        }
        if (old != i) {
            beginMoveRows({}, old, old, {}, i);
            _rows.move(old, i);
            endMoveRows();
        }
        QVector<int> roles;
        if (_rows[i].top != row.top)
            roles.append(TopRole);
        if (_rows[i].payload != row.payload) {
            _residentMeasurements.remove(row.key);
            roles.append(PayloadRole);
        }
        _rows[i] = row;
        if (!roles.isEmpty())
            emit dataChanged(index(i), index(i), roles);
    }
}


void VirtualListModel::insertGeometry(int first, int count)
{
    const auto anchor = _geometry.anchorForInsert(_offset, atEnd(),
        _geometry.maximumOffset(_height) > 0, first, count, true);
    _geometry.insert(first, count, EstimatedHeight);
    publishGeometry(anchor);
}

void VirtualListModel::removeGeometry(int first, int count)
{
    const auto anchor = _geometry.anchorForRemoval(_offset, atEnd(),
        _geometry.maximumOffset(_height) > 0, first, count);
    _geometry.remove(first, count);
    publishGeometry(anchor);
}

void VirtualListModel::promoteRow(const QString& oldKey, const QString& newKey, const QVariantMap& payload)
{
    for (int row = 0; row < _rows.size(); ++row) {
        if (_rows[row].key != oldKey)
            continue;
        _residentMeasurements.remove(oldKey);
        _rows[row].key = newKey;
        _rows[row].payload = payload;
        emit dataChanged(index(row), index(row), {KeyRole, PayloadRole});
        break;
    }
    scheduleRefresh();
}

} // namespace Mattermost
