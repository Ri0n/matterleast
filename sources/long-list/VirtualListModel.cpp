// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "VirtualListModel.h"
#include <QTimer>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <utility>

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
    case RevisionRole: return row.revision;
    default: return {};
    }
}


QHash<int, QByteArray> VirtualListModel::roleNames() const
{
    return {{KeyRole, "rowKey"}, {TopRole, "rowTop"}, {PayloadRole, "rowData"}, {RevisionRole, "rowRevision"}};
}


void VirtualListModel::setEstimatedItemHeight(int height)
{
    height = qBound(1, height, 1000000);
    if (_estimatedItemHeight == height)
        return;
    const auto anchor = _geometry.captureAnchor(_offset, atTail());
    _estimatedItemHeight = height;
    if (_geometry.reestimateUnmeasured(height)
        && !restoreSpecialAnchor() && !restoreSeekAnchor())
        publishGeometry(anchor, true);
    emit estimatedItemHeightChanged();
}

void VirtualListModel::resetGeometry(bool preserveSeek)
{
    _geometry.reset(logicalCount(), _estimatedItemHeight, preserveSeek);
    demandCoordinatesChanged();
}

void VirtualListModel::beginThumbDrag()
{
    cancelSeek();
    _readingUpwards = false;
    _thumbDragging = true;
    emit edgeChanged();
}

void VirtualListModel::endThumbDrag(qreal offset)
{
    if (!_thumbDragging)
        return;
    _thumbDragging = false;
    setViewport(offset, _height, _width);
    emit edgeChanged();
    if (!_tail && _height > 0) {
        const int target = _geometry.logicalTarget(_offset, _height);
        if (target >= 0 && _geometry.hasMissingItems(_geometry.visibleRange(_offset, _height))
            && _geometry.beginSeek(target)) {
            demandCoordinatesChanged();
            seekStarted();
            restoreSeekAnchor();
            return;
        }
    }
    _geometry.invalidateViewportSync();
    scheduleRefresh();
}

void VirtualListModel::cancelSeek()
{
    if (!_geometry.hasSeek())
        return;
    _geometry.clearSeek();
    _geometry.clearPendingRequests();
    _geometry.invalidateViewportSync();
    demandCoordinatesChanged();
    emit edgeChanged();
    scheduleRefresh();
}

bool VirtualListModel::resolveSeekTarget(int index, quint64 generation)
{
    if (!_geometry.resolveSeek(index, generation))
        return false;
    _geometry.invalidateViewportSync();
    restoreSeekAnchor();
    return true;
}

bool VirtualListModel::seekTargetMeasured() const
{
    if (!_geometry.hasSeek())
        return true;
    const int target = _geometry.seekTarget();
    if (!_geometry.isAvailable(target) || !_geometry.isMeasured(target))
        return false;
    const auto top = _geometry.prefixHeight(target);
    for (const auto& row : _rows) {
        if (row.top == top && logicalIndex(row.key) == target
            && _residentMeasurements.value(row.key) == _geometry.value(target))
            return true;
    }
    return false;
}

bool VirtualListModel::restoreSeekAnchor()
{
    if (!_geometry.hasSeek() || !_height || _thumbDragging)
        return false;
    _tail = false;
    _offset = qBound<qint64>(0, _geometry.seekOffset(_geometry.seekTarget(), _height),
                            _geometry.maximumOffset(_height));
    publishGeometry(_geometry.captureAnchor(_offset, false));
    return true;
}


void VirtualListModel::remapGeometry()
{
    auto anchor = _geometry.captureAnchor(_offset, atTail());
    QString identity;
    qint64 within = 0;
    if (!atTail()) {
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
    QString seekIdentity;
    const auto seekTop = _geometry.hasSeek() ? _geometry.prefixHeight(_geometry.seekTarget()) : -1;
    QVector<QPair<QString, int>> measured;
    for (const auto& row : _rows) {
        if (row.top == seekTop)
            seekIdentity = row.key;
        const int oldIndex = _geometry.indexAtPixel(row.top);
        if (oldIndex >= 0 && _geometry.isMeasured(oldIndex))
            measured.append({row.key, _geometry.value(oldIndex)});
    }
    resetGeometry(true);
    if (_geometry.size()) {
        if (_geometry.hasSeek() && !seekIdentity.isEmpty()) {
            const int index = logicalIndex(seekIdentity);
            if (index >= 0)
                _geometry.remapSeek(index);
            else
                cancelSeek();
        }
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
    if (!restoreSpecialAnchor() && !restoreSeekAnchor())
        publishGeometry(anchor, true);
}


void VirtualListModel::publishGeometry(const LongListCore::ViewAnchor& anchor, bool preserveMotion, Refresh scope)
{
    const auto previousOffset = _offset;
    if (_tail)
        _offset = _geometry.maximumOffset(_height);
    else
        _offset = qBound<qint64>(0, _geometry.restoreAnchor(anchor, _offset, _height),
                                 _geometry.maximumOffset(_height));
    _adjusting = true;
    // Reposition the bounded resident projection in this transaction, before
    // moving the viewport. Payload/demand reconciliation remains deferred.
    int firstChanged = -1;
    int lastChanged = -1;
    for (int row = 0; row < _rows.size(); ++row) {
        const int logical = logicalIndex(_rows.at(row).key);
        if (logical < 0 || logical >= _geometry.size())
            continue;
        const auto top = _geometry.prefixHeight(logical);
        if (_rows.at(row).top == top)
            continue;
        _rows[row].top = top;
        if (firstChanged < 0)
            firstChanged = row;
        lastChanged = row;
    }
    if (firstChanged >= 0)
        emit dataChanged(index(firstChanged), index(lastChanged), {TopRole});
    emit extentChanged();
    emit edgeChanged();
    emit viewportOffsetChanged();
    emit offsetRequested(qreal(_offset), preserveMotion, qreal(_offset - previousOffset));
    _adjusting = false;
    scheduleRefresh(scope);
}


int VirtualListModel::rowHeight(const QString& key) const
{
    const int index = logicalIndex(key);
    return index >= 0 && index < _geometry.size() ? _geometry.value(index) : 0;
}

void VirtualListModel::setViewport(qreal offset, qreal height, qreal width)
{
    if (_adjusting || !qIsFinite(offset) || !qIsFinite(height) || !qIsFinite(width))
        return;
    const int nextHeight = qMax(0, qRound(height));
    const int nextWidth = qMax(0, qRound(width));
    const bool resized = nextHeight != _height || nextWidth != _width;
    if (resized) {
        const auto anchor = _geometry.captureAnchor(_offset, atTail());
        if (nextWidth != _width) {
            _residentMeasurements.clear();
            _pendingMeasurements.clear();
            for (auto& row : _rows)
                row.revision = nextRevision();
            if (!_rows.isEmpty())
                emit dataChanged(index(0), index(int(_rows.size()) - 1), {RevisionRole});
            resetGeometry(true);
        }
        _height = nextHeight;
        _width = nextWidth;
        _geometry.invalidateViewportSync();
        if (!restoreSpecialAnchor() && !restoreSeekAnchor())
            publishGeometry(anchor);
        return;
    }
    const auto previousRange = desiredRange();
    const auto maximum = _geometry.maximumOffset(_height);
    const auto nextOffset = qBound<qint64>(0, qRound64(offset), maximum);
    const bool offsetChanged = _offset != nextOffset;
    if (nextOffset < _offset)
        viewportScrolledUp();
    _offset = nextOffset;
    // Match the desktop's exact bottom intent. A fitting list cannot
    // infer a new sticky-end intent merely from its zero scroll range.
    const bool nextTail = maximum > 0 ? offset >= qreal(maximum) : _tail;
    if (_tail != nextTail) {
        _tail = nextTail;
        emit edgeChanged();
    }
    if (offsetChanged)
        emit viewportOffsetChanged();
    // Moving within the same logical buffer does not rebuild payload maps.
    // Source changes and geometry transactions schedule their own refresh.
    if (previousRange != desiredRange())
        scheduleRefresh(Refresh::Viewport);
}


QString VirtualListModel::nextRevision()
{
    return QString::number(++_nextRevision);
}

void VirtualListModel::measure(const QString& key, qreal height, qreal width)
{
    if (!qIsFinite(height) || !qIsFinite(width) || height <= 0 || qRound(width) != _width)
        return;
    const auto row = std::find_if(_rows.cbegin(), _rows.cend(),
        [&key](const Row& item) { return item.key == key; });
    if (row == _rows.cend())
        return;
    const int measured = qCeil(qBound<qreal>(1, height, 1000000));
    applyMeasurements({{key, {row->revision, measured, _width}}});
}

void VirtualListModel::queueMeasurement(const QString& key, const QString& revision,
                                         qreal height, qreal width)
{
    if (!qIsFinite(height) || !qIsFinite(width) || height <= 0 || qRound(width) != _width)
        return;
    const auto row = std::find_if(_rows.cbegin(), _rows.cend(),
        [&key, &revision](const Row& item) { return item.key == key && item.revision == revision; });
    if (row == _rows.cend())
        return;
    const int measured = qCeil(qBound<qreal>(1, height, 1000000));
    if (_residentMeasurements.value(key) != measured)
        _residentMeasurements.remove(key); // old lower-edge evidence is invalid immediately
    _pendingMeasurements.insert(key, {revision, measured, _width});
    if (_measurementScheduled)
        return;
    _measurementScheduled = true;
    QTimer::singleShot(0, this, [this] {
        _measurementScheduled = false;
        QHash<QString, Measurement> pending;
        pending.swap(_pendingMeasurements);
        applyMeasurements(pending);
    });
}

void VirtualListModel::applyMeasurements(const QHash<QString, Measurement>& measurements)
{
    const auto anchor = _geometry.measurementAnchor(_offset, _height, atTail(), _readingUpwards);
    bool geometryChanged = false;
    bool residentChanged = false;
    for (auto it = measurements.cbegin(); it != measurements.cend(); ++it) {
        const auto& key = it.key();
        const auto& measurement = it.value();
        if (measurement.width != _width)
            continue;
        const auto row = std::find_if(_rows.cbegin(), _rows.cend(), [&key, &measurement](const Row& item) {
            return item.key == key && item.revision == measurement.revision;
        });
        const int index = logicalIndex(key);
        if (row == _rows.cend() || index < 0 || index >= _geometry.size())
            continue;
        residentChanged |= _residentMeasurements.value(key) != measurement.height;
        _residentMeasurements.insert(key, measurement.height);
        geometryChanged |= _geometry.measureHeight(index, measurement.height);
    }
    // Commit the whole batch against one anchor. Same-height delegate
    // reports are not viewport/demand transactions.
    if ((geometryChanged || residentChanged) && (restoreSpecialAnchor() || restoreSeekAnchor())) {
        // Explicit semantic navigation owns the resulting offset.
    } else if (geometryChanged) {
        publishGeometry(anchor, true, Refresh::Viewport);
    }
    if (residentChanged)
        emit residentMeasurementChanged();
}

LongListCore::Range VirtualListModel::desiredRange() const
{
    const auto desired = _geometry.hasSeek()
        ? _geometry.seekRange(_geometry.seekTarget(), SeekSeedCount,
                             _geometry.isMeasured(_geometry.seekTarget()), _offset, _height, 1)
        : _geometry.desiredRange(_offset, _height, 1);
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
    const int center = _geometry.hasSeek() ? _geometry.seekTarget() : desired.center();
    for (int index : LongListCore::evictionPlan(ordered, desired, center, DelegateBudget))
        indices.remove(index);
    ordered.erase(std::remove_if(ordered.begin(), ordered.end(),
        [&indices](int index) { return !indices.contains(index); }), ordered.end());
    return ordered;
}

void VirtualListModel::scheduleRefresh(Refresh scope)
{
    // A coalesced source change must win over scrolling in either order.
    if (_pendingRefresh != Refresh::None) {
        if (scope == Refresh::Full)
            _pendingRefresh = scope;
        return;
    }
    _pendingRefresh = scope;
    QTimer::singleShot(0, this, [this] {
        refresh(std::exchange(_pendingRefresh, Refresh::None));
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
    QSet<QString> resident;
    for (const auto& row : std::as_const(_rows))
        resident.insert(row.key);
    for (int i = 0; i < next.size(); ++i) {
        const auto& row = next.at(i);
        int old = i;
        while (old < _rows.size() && _rows.at(old).key != row.key)
            ++old;
        if (old == _rows.size()) {
            // Notify the Quick Repeater once for each contiguous new range,
            // not once per delegate. Existing row identities stay intact.
            int last = i;
            while (last + 1 < next.size() && !resident.contains(next.at(last + 1).key))
                ++last;
            beginInsertRows({}, i, last);
            for (int j = i; j <= last; ++j) {
                auto inserted = next.at(j);
                inserted.revision = nextRevision();
                _rows.insert(j, inserted);
            }
            endInsertRows();
            i = last;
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
        auto replacement = row;
        replacement.revision = _rows[i].revision;
        if (_rows[i].payload != row.payload) {
            _residentMeasurements.remove(row.key);
            replacement.revision = nextRevision();
            roles.append(PayloadRole);
            roles.append(RevisionRole);
        }
        _rows[i] = replacement;
        if (!roles.isEmpty())
            emit dataChanged(index(i), index(i), roles);
    }
}


void VirtualListModel::insertGeometry(int first, int count)
{
    const auto anchor = _geometry.anchorForInsert(_offset, atTail(),
        _geometry.maximumOffset(_height) > 0, first, count, true);
    _geometry.shiftNavigationForInsert(first, count);
    _geometry.insert(first, count, _estimatedItemHeight);
    demandCoordinatesChanged();
    if (!restoreSpecialAnchor() && !restoreSeekAnchor())
        publishGeometry(anchor, true);
}

void VirtualListModel::removeGeometry(int first, int count)
{
    const auto anchor = _geometry.anchorForRemoval(_offset, atTail(),
        _geometry.maximumOffset(_height) > 0, first, count);
    _geometry.shiftNavigationForRemoval(first, count);
    _geometry.remove(first, count);
    demandCoordinatesChanged();
    if (!restoreSpecialAnchor() && !restoreSeekAnchor())
        publishGeometry(anchor, true);
}

void VirtualListModel::promoteRow(const QString& oldKey, const QString& newKey, const QVariantMap& payload)
{
    for (int row = 0; row < _rows.size(); ++row) {
        if (_rows[row].key != oldKey)
            continue;
        _residentMeasurements.remove(oldKey);
        _rows[row].key = newKey;
        _rows[row].payload = payload;
        _rows[row].revision = nextRevision();
        emit dataChanged(index(row), index(row), {KeyRole, PayloadRole, RevisionRole});
        break;
    }
    scheduleRefresh();
}

} // namespace Mattermost
