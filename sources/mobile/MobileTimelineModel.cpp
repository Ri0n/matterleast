// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileTimelineModel.h"

#include <QTimer>
#include <algorithm>
#include <QtMath>
#include <QSet>
#include "backend/PostRepository.h"

#include "backend/PendingPostService.h"
#include "backend/types/BackendPost.h"
#include "chat-area/OutboxPostSource.h"

namespace Mattermost {

MobileTimelineModel::MobileTimelineModel(QObject* parent) : QAbstractListModel(parent) {}

MobileTimelineModel::~MobileTimelineModel()
{
    _leases.clear();
    // Tear down callbacks while the geometry and model are still alive.
    if (_source) {
        disconnect(_source, nullptr, this, nullptr);
        delete _source.data();
    }
}

int MobileTimelineModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(_rows.size());
}

QVariant MobileTimelineModel::data(const QModelIndex& index, int role) const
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

QHash<int, QByteArray> MobileTimelineModel::roleNames() const
{
    return {{KeyRole, "rowKey"}, {TopRole, "rowTop"}, {PayloadRole, "rowData"}};
}

void MobileTimelineModel::setSource(AbstractPostSource* source, PostRepository* repository,
                                    const QString& loginUserId)
{
    if (_source == source && _repository == repository) {
        if (_loginUserId != loginUserId) {
            _loginUserId = loginUserId;
            scheduleRefresh();
        }
        return;
    }
    _leases.clear();
    if (_source) {
        disconnect(_source, nullptr, this, nullptr);
        delete _source.data();
    }
    beginResetModel();
    _rows.clear();
    _source = source;
    _repository = repository;
    _loginUserId = loginUserId;
    _requestPending = false;
    _earlierPending = false;
    _serverUnreadCount = 0;
    _firstUnreadId.clear();
    _observedReadId.clear();
    _observedReadAt = 0;
    _observedTail = false;
    _restoreAnchor.reset();
    _manualUnreadGate.clear();
    _residentMeasurements.clear();
    _tail = true;
    _offset = 0;
    resetGeometry();
    endResetModel();
    if (source) {
        source->setParent(this);
        source->authoritativeSource()->setRecoveryDemand(true);
        connect(source, &AbstractPostSource::itemsInserted, this, [this](int first, int count) {
            const auto anchor = _geometry.anchorForInsert(_offset, atEnd(),
                _geometry.maximumOffset(_height) > 0, first, count, true);
            _geometry.insert(first, count, EstimatedHeight);
            publishGeometry(anchor);
        });
        connect(source, &AbstractPostSource::itemsRemoved, this, [this](int first, int count) {
            const auto anchor = _geometry.anchorForRemoval(_offset, atEnd(),
                _geometry.maximumOffset(_height) > 0, first, count);
            _geometry.remove(first, count);
            publishGeometry(anchor);
        });
        connect(source, &AbstractPostSource::itemCountChanged, this, [this](int count) {
            if (count != _geometry.size())
                remapGeometry();
        });
        connect(source, &AbstractPostSource::layoutChanged, this, [this] { remapGeometry(); });
        connect(source, &AbstractPostSource::rangeAvailable, this, [this] {
            if (_restoreAnchor)
                tryRestoreViewport();
            scheduleRefresh();
        });
        connect(source, &AbstractPostSource::bodyAvailabilityChanged, this, [this] { scheduleRefresh(); });
        connect(source, &AbstractPostSource::rangeRequestFinished, this, [this] {
            _requestPending = false;
            _earlierPending = false;
            _geometry.clearPendingRequests();
            if (_geometry.shouldSyncAfterCompletion(desiredRange()))
                _geometry.invalidateViewportSync();
            scheduleRefresh();
        });
        if (auto* outbox = qobject_cast<OutboxPostSource*>(source)) {
            connect(outbox, &OutboxPostSource::pendingPresentationChanged, this,
                    [this] { scheduleRefresh(); });
            connect(outbox, &OutboxPostSource::pendingPromoted, this,
                    [this](int index, const QString& pending, const QString& confirmed) {
                for (int row = 0; row < _rows.size(); ++row) {
                    if (_rows[row].key != pending)
                        continue;
                    _residentMeasurements.remove(pending);
                    _rows[row].key = confirmed;
                    _rows[row].payload = payloadAt(index);
                    emit dataChanged(this->index(row), this->index(row), {KeyRole, PayloadRole});
                    break;
                }
                scheduleRefresh();
            });
        }
    }
    jumpToEnd();
}

void MobileTimelineModel::resetGeometry()
{
    _geometry.reset(_source ? _source->itemCount() : 0, EstimatedHeight);
}

bool MobileTimelineModel::atEnd() const
{
    return _tail;
}

void MobileTimelineModel::remapGeometry()
{
    auto anchor = _geometry.captureAnchor(_offset, atEnd());
    QString identity;
    qint64 within = 0;
    if (!atEnd()) {
        for (const auto& row : _rows) {
            if (row.top <= _offset) {
                identity = row.key;
                within = _offset - row.top;
            } else {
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
    if (_source) {
        for (const auto& entry : measured) {
            const int index = _source->indexOfPost(entry.first);
            if (index >= 0)
                _geometry.measureHeight(index, entry.second);
        }
        if (!identity.isEmpty()) {
            const int index = _source->indexOfPost(identity);
            if (index >= 0) {
                anchor.kind = LongListCore::ViewAnchor::Item;
                anchor.index = index;
                anchor.offsetInsideItem = within;
            }
        }
    }
    if (!_restoreAnchor || !tryRestoreViewport())
        publishGeometry(anchor);
}

void MobileTimelineModel::publishGeometry(const LongListCore::ViewAnchor& anchor)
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

void MobileTimelineModel::setViewport(qreal offset, qreal height, qreal width)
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
        if (!_restoreAnchor || !tryRestoreViewport())
            publishGeometry(anchor);
        return;
    }
    _offset = qBound<qint64>(0, qRound64(offset), _geometry.maximumOffset(_height));
    const bool nextTail = _geometry.maximumOffset(_height) - _offset <= 2;
    if (_tail != nextTail) {
        _tail = nextTail;
        emit edgeChanged();
    }
    scheduleRefresh();
}

void MobileTimelineModel::measure(const QString& key, qreal height, qreal width)
{
    if (!_source || !qIsFinite(height) || height <= 0 || qRound(width) != _width)
        return;
    const int index = _source->indexOfPost(key);
    if (index < 0 || std::none_of(_rows.cbegin(), _rows.cend(),
            [&key](const Row& row) { return row.key == key; }))
        return;
    const int measured = qCeil(qBound<qreal>(1, height, 1000000));
    const bool changed = _residentMeasurements.value(key, 0) != measured;
    _residentMeasurements.insert(key, measured);
    const auto anchor = _geometry.captureAnchor(_offset, atEnd());
    if (_geometry.measureHeight(index, measured))
        publishGeometry(anchor);
    if (_restoreAnchor && key == _restoreAnchor->postId)
        tryRestoreViewport();
    if (changed)
        emit residentMeasurementChanged();
}

std::optional<NavigationTabsModel::ViewportAnchor> MobileTimelineModel::viewportBookmark() const
{
    if (!_source || _tail || _restoreAnchor || !_height)
        return std::nullopt;
    const auto visible = _geometry.visibleRange(_offset, _height);
    if (!visible.isValid())
        return std::nullopt;
    // Match the desktop's semantic coordinate system: the row's center
    // relative to the viewport center, normalized by viewport height.
    const int center = _geometry.indexAtPixel(_offset + _height / 2);
    const auto choose = [this, &visible](int index)
        -> std::optional<NavigationTabsModel::ViewportAnchor> {
        if (!visible.contains(index) || !_source->isAuthoritativeRow(index)
            || !_geometry.isMeasured(index))
            return std::nullopt;
        const auto id = _source->postIdAt(index);
        if (id.isEmpty() || !_source->isPostPositionAuthoritative(id)
            || _residentMeasurements.value(id) != _geometry.value(index))
            return std::nullopt;
        qreal fraction = 0;
        if (!_geometry.captureSemanticAnchorFraction(index, LongListCore::SemanticAnchorPoint::ItemCenter,
                                                      _offset, _height, fraction))
            return std::nullopt;
        return NavigationTabsModel::ViewportAnchor{id, false, fraction};
    };
    for (int distance = 0; distance < visible.count(); ++distance) {
        if (auto result = choose(center - distance))
            return result;
        if (distance)
            if (auto result = choose(center + distance))
                return result;
    }
    return std::nullopt;
}

void MobileTimelineModel::beginViewportRestore(const NavigationTabsModel::ViewportAnchor& anchor)
{
    if (anchor.isValid())
        _restoreAnchor = anchor;
}

bool MobileTimelineModel::tryRestoreViewport()
{
    if (!_source || !_restoreAnchor)
        return false;
    const int index = _source->indexOfPost(_restoreAnchor->postId);
    if (index < 0 || index >= _geometry.size())
        return false;
    _tail = false;
    const auto height = _geometry.value(index);
    const auto point = _restoreAnchor->bottom ? LongListCore::SemanticAnchorPoint::ItemBottom
                                               : LongListCore::SemanticAnchorPoint::ItemCenter;
    _offset = qBound<qint64>(0, _geometry.lockedOffset(index, _height, 0, true,
                                                      point, _restoreAnchor->fraction),
                            _geometry.maximumOffset(_height));
    const bool ready = _height > 0 && _geometry.isMeasured(index)
        && _residentMeasurements.value(_restoreAnchor->postId) == height
        && _source->isPostPositionAuthoritative(_restoreAnchor->postId);
    if (ready)
        _restoreAnchor.reset();
    publishGeometry(_geometry.captureAnchor(_offset, false));
    return true;
}

void MobileTimelineModel::cancelViewportRestore()
{
    if (!_restoreAnchor)
        return;
    _restoreAnchor.reset();
    emit edgeChanged();
}

MobileTimelineModel::ReadCheckpoint MobileTimelineModel::readCheckpoint(bool requireNextPost) const
{
    if (!_source || _manualUnreadGate.active() || _restoreAnchor || _observedReadId.isEmpty())
        return {};
    const int index = _source->indexOfPost(_observedReadId);
    if (index < 0 || index + 1 >= _source->authoritativeItemCount()
        || !_source->isPostPositionAuthoritative(_observedReadId)
        || !_source->isAuthoritativeRow(index))
        return {};
    if (!requireNextPost)
        return {_observedReadAt, {}};
    if (!_source->isAuthoritativeRow(index + 1) || !_source->isAvailable(index + 1))
        return {};
    const auto* next = _source->postAt(index + 1);
    if (!next || !_source->isPostPositionAuthoritative(next->id))
        return {};
    return {_observedReadAt, next->id};
}

quint64 MobileTimelineModel::observedAuthoritativeTailAt() const
{
    if (!_source || _observedReadId.isEmpty() || _manualUnreadGate.active() || _restoreAnchor)
        return 0;
    const int tail = _source->authoritativeItemCount() - 1;
    return tail >= 0 && _source->isAuthoritativeRow(tail)
        && _source->postIdAt(tail) == _observedReadId
        && _source->isPostPositionAuthoritative(_observedReadId) ? _observedReadAt : 0;
}

void MobileTimelineModel::jumpToEnd()
{
    cancelViewportRestore();
    _tail = true;
    publishGeometry({LongListCore::ViewAnchor::Bottom, -1, 0});
}

quint64 MobileTimelineModel::unreadCount() const
{
    return _source ? _source->unreadCountAfter(_serverUnreadCount, _observedReadId) : 0;
}

void MobileTimelineModel::setUnreadState(quint64 count, const QString& firstUnreadId)
{
    if (_serverUnreadCount == count && _firstUnreadId == firstUnreadId)
        return;
    _serverUnreadCount = count;
    _firstUnreadId = firstUnreadId;
    emit edgeChanged();
}

void MobileTimelineModel::resetReadObservation(const QString& manualUnreadPostId, bool preserveManualGate)
{
    _observedReadId.clear();
    _observedReadAt = 0;
    _observedTail = false;
    if (!preserveManualGate) {
        const int index = _source ? _source->indexOfPost(manualUnreadPostId) : -1;
        _manualUnreadGate.markUnread(manualUnreadPostId,
                                    index >= 0 && lowerEdgeVisible(manualUnreadPostId, index));
    }
    emit edgeChanged();
}

void MobileTimelineModel::jumpToUnreadOrEnd()
{
    if (_source) {
        const int target = _source->firstUnreadIndex(unreadCount(), _observedReadId, _firstUnreadId);
        if (target >= 0 && target < _geometry.size()) {
            const qint64 top = _geometry.prefixHeight(target);
            const qint64 bottom = _geometry.prefixHeight(target + 1);
            // A measured fitting row is aligned at the bottom; an unmeasured
            // or oversized one starts at its top, as in the widget frontend.
            if (top < _offset || bottom > _offset + _height) {
                _tail = false;
                const qint64 desired = _geometry.isMeasured(target) && bottom - top <= _height
                    ? bottom - _height : top;
                _offset = qBound<qint64>(0, desired, _geometry.maximumOffset(_height));
                publishGeometry(_geometry.captureAnchor(_offset, false));
                return;
            }
        }
    }
    jumpToEnd();
}

bool MobileTimelineModel::lowerEdgeVisible(const QString& key, int index) const
{
    if (!_source || index < 0 || index >= _geometry.size()
        || !_source->isAvailable(index) || !_geometry.isMeasured(index)
        || _residentMeasurements.value(key, 0) != _geometry.value(index))
        return false;
    const auto top = _geometry.prefixHeight(index);
    // A geometry transaction can publish the new offset before the delegate
    // positions are reconciled. Do not read from that intermediate state.
    const auto row = std::find_if(_rows.cbegin(), _rows.cend(),
        [&key](const Row& item) { return item.key == key; });
    return row != _rows.cend() && row->top == top
        && (LongListCore::visibility(top - _offset, _geometry.value(index), _height)
            & LongListCore::Bottom);
}

void MobileTimelineModel::observeVisibleEdges(bool active)
{
    if (!active || !_source || _height <= 0 || _restoreAnchor)
        return;
    QVector<int> indices;
    indices.reserve(_rows.size());
    for (const auto& row : _rows) {
        const int index = _source->indexOfPost(row.key);
        if (index >= 0)
            indices.append(index);
    }
    int index = -1;
    const BackendPost* newest = _source->newestAuthoritativePost(indices,
        [this](int row) {
            const auto id = _source->postIdAt(row);
            return _source->isPostPositionAuthoritative(id) && lowerEdgeVisible(id, row);
        }, index);
    if (_manualUnreadGate.active()) {
        const auto id = _manualUnreadGate.postId();
        const int markerIndex = _source->indexOfPost(id);
        const auto* marker = markerIndex >= 0 ? _source->postAt(markerIndex) : nullptr;
        const auto position = [](const BackendPost* post) -> ManualUnreadVisibilityGate::Position {
            return post ? ManualUnreadVisibilityGate::Position{post->id, post->create_at}
                        : ManualUnreadVisibilityGate::Position{};
        };
        const auto observation = _manualUnreadGate.observe(
            lowerEdgeVisible(id, markerIndex), position(marker), position(newest));
        if (observation.blocked)
            return;
        const int highIndex = _source->indexOfPost(observation.highWaterPostId);
        const auto* high = highIndex >= 0 && _source->isAuthoritativeRow(highIndex)
            ? _source->postAt(highIndex) : nullptr;
        if (high && _source->isPostPositionAuthoritative(high->id)
            && (!newest || AbstractPostSource::isPostChronologicallyAfter(*high, *newest))) {
            newest = high;
            index = highIndex;
        }
    }
    if (!newest)
        return;
    const bool tail = index == _source->authoritativeItemCount() - 1;
    const bool advances = newest->create_at > _observedReadAt
        || (newest->create_at == _observedReadAt && newest->id > _observedReadId);
    if (!advances && !(tail && !_observedTail && newest->id == _observedReadId))
        return;
    _observedReadAt = newest->create_at;
    _observedReadId = newest->id;
    _observedTail = tail;
    const auto id = _observedReadId;
    emit edgeChanged();
    emit visiblePostObserved(id, tail);
}

void MobileTimelineModel::loadEarlier()
{
    if (canLoadEarlier() && !_earlierPending && !_requestPending) {
        _earlierPending = true;
        _tail = false;
        emit edgeChanged();
        _source->requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 0);
    }
}

void MobileTimelineModel::retryDemand()
{
    _geometry.invalidateViewportSync();
    scheduleRefresh();
}

void MobileTimelineModel::contentChanged()
{
    scheduleRefresh();
}

LongListCore::Range MobileTimelineModel::desiredRange() const
{
    const auto desired = _geometry.desiredRange(_offset, _height, 1);
    return _geometry.planSync(desired, DelegateBudget).desired;
}

void MobileTimelineModel::scheduleRefresh()
{
    if (_refreshScheduled)
        return;
    _refreshScheduled = true;
    QTimer::singleShot(0, this, [this] {
        _refreshScheduled = false;
        refresh();
    });
}

QVariantMap MobileTimelineModel::postPayload(const BackendPost& body, const QString& loginUserId)
{
    const auto* post = &body;
    QString text = post->isDeleted ? tr("Message deleted") : post->message;
    QVariantList media;
    bool otherAttachments = false;
    if (!post->isDeleted) {
        for (const auto& file : post->files) {
            const bool video = file.mimeType.startsWith(QLatin1String("video/"), Qt::CaseInsensitive);
            const bool image = file.mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive);
            if (!file.id.isEmpty() && (image || video)) {
                media.append(QVariantMap{
                    {QStringLiteral("id"), file.id}, {QStringLiteral("name"), file.name},
                    {QStringLiteral("width"), file.imageSize.width()},
                    {QStringLiteral("height"), file.imageSize.height()},
                    {QStringLiteral("video"), video},
                    {QStringLiteral("allowOriginal"),
                        image && file.mimeType.compare(QLatin1String("image/svg+xml"), Qt::CaseInsensitive) != 0
                        && file.extension.compare(QLatin1String("svg"), Qt::CaseInsensitive) != 0
                        && file.extension.compare(QLatin1String("svgz"), Qt::CaseInsensitive) != 0}});
            } else {
                otherAttachments = true;
            }
        }
    }
    if (otherAttachments)
        text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + tr("[Attachments]");
    QVariantList reactions;
    if (!post->isDeleted && !post->hidden) {
        for (const auto& reaction : post->reactions) {
            if (reaction.second.isEmpty())
                continue;
            reactions.append(QVariantMap{{QStringLiteral("name"), reaction.first},
                {QStringLiteral("count"), int(reaction.second.size())},
                {QStringLiteral("mine"), !loginUserId.isEmpty() && reaction.second.contains(loginUserId)}});
        }
    }
    return {{QStringLiteral("message"), text},
            {QStringLiteral("media"), media},
            {QStringLiteral("reactions"), reactions},
            {QStringLiteral("threadAvailable"), !post->isDeleted && !post->hidden && post->root_id.isEmpty()},
            {QStringLiteral("replyCount"), int(std::clamp<int64_t>(post->reply_count, 0, 2147483647))},
            {QStringLiteral("author"), post->getDisplayAuthorName()},
            {QStringLiteral("authorId"), post->user_id},
            {QStringLiteral("avatarDigest"), post->author ? post->author->avatar.contentDigest() : QString()},
            {QStringLiteral("outgoing"), post->isOwnPost()},
            {QStringLiteral("timestamp"), post->getCreationTime().toLocalTime().toString(QStringLiteral("HH:mm"))},

            {QStringLiteral("edited"), post->edit_at != 0}};
}

QVariantMap MobileTimelineModel::payloadAt(int index) const
{
    const auto* post = _source ? _source->postAt(index) : nullptr;
    if (!post)
        return {};
    auto result = postPayload(*post, _loginUserId);
    QString delivery;
    bool failed = false;
    if (const auto* outbox = qobject_cast<const OutboxPostSource*>(_source.data())) {
        if (const auto* pending = outbox->pendingPostAt(index)) {
            delivery = PendingPostService::stateText(pending->state, pending->attemptCount,
                pending->interveningPostCount, pending->failureText);
            failed = pending->state == PendingPostState::Failed
                || pending->state == PendingPostState::Blocked;
        }
    }
    result.insert(QStringLiteral("delivery"), delivery);
    result.insert(QStringLiteral("failed"), failed);
    result.insert(QStringLiteral("threadAvailable"),
                  _source->isAuthoritativeRow(index) && result.value(QStringLiteral("threadAvailable")).toBool());
    return result;
}

void MobileTimelineModel::refresh()
{
    if (!_source || !_height || !_width) {
        _leases.clear();
        reconcile({});
        return;
    }
    if (_geometry.size() != _source->itemCount()) {
        remapGeometry();
        return;
    }
    const auto desired = desiredRange();
    QVector<Row> next;
    bool availabilityChanged = false;
    if (desired.isValid()) {
        for (int i = desired.first; i <= desired.last; ++i) {
            const bool ready = _source->isAvailable(i);
            if (ready != _geometry.isAvailable(i)) {
                _geometry.setAvailable(i, ready);
                availabilityChanged = true;
            }
            if (!ready)
                continue;
            const QString id = _source->postIdAt(i);
            auto payload = payloadAt(i);
            if (!id.isEmpty() && !payload.isEmpty())
                next.append({id, _geometry.prefixHeight(i), std::move(payload)});
        }
    }
    // Keep only bodies represented by resident delegates leased. This lets
    // the shared cache evict cold history and revalidate visible bodies.
    QSet<QString> resident;
    for (const auto& row : next) {
        resident.insert(row.key);
        if (!_repository)
            continue;
        const auto* body = _source->postAt(_source->indexOfPost(row.key));
        if (!body)
            continue;
        auto lease = _leases.find(row.key);
        if (lease == _leases.end() || lease->second.get() != body)
            _leases.insert_or_assign(row.key, _repository->leasePost(*body));
    }
    for (auto it = _leases.begin(); it != _leases.end();) {
        if (!resident.contains(it->first))
            it = _leases.erase(it);
        else
            ++it;
    }
    reconcile(next);
    if (availabilityChanged)
        _geometry.invalidateViewportSync();
    if (!_requestPending && desired.isValid() && _geometry.needsViewportSync(desired)) {
        _geometry.noteViewportSync(desired);
        const auto missing = _geometry.takeMissingRange(desired);
        if (missing.isValid()) {
            _requestPending = true;
            _source->requestRange(missing.first, missing.last,
                _restoreAnchor ? AbstractPostSource::RequestReason::EnsureVisible
                               : AbstractPostSource::RequestReason::Scroll, 0);
        }
    }
}

void MobileTimelineModel::reconcile(const QVector<Row>& next)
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
        QList<int> roles;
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

} // namespace Mattermost
