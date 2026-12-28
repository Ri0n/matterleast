// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "TimelineModel.h"

#include <QDateTime>
#include <QTimer>
#include <QLoggingCategory>
#include <algorithm>
#include <cmath>
#include <QtMath>
#include <QSet>
#include "backend/PostRepository.h"
#include "backend/PostProps.h"
#include "backend/KTalkService.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/post/PostForwardPolicy.h"
#include "chat-area/post/PostStructuredProjection.h"
#include "chat-area/post/PostTimestampPresentation.h"

#include "backend/PendingPostService.h"
#include "backend/ReadReceiptService.h"
#include "backend/types/BackendPost.h"
#include "backend/types/UserCustomStatus.h"
#include "backend/types/BackendPoll.h"
#include "chat-area/OutboxPostSource.h"
#include "chat-area/ThreadPostSource.h"
#include "chat-area/ChannelPostSource.h"
#include "options/MLOptions.h"
#include "Settings.h"

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(lcMobileTimeline, "mattermost.timeline.mobile.model", QtWarningMsg)
}

TimelineModel::TimelineModel(QObject* parent, TimestampMode mode)
    : VirtualListModel(parent), _timestampMode(mode)
{
    if (_timestampMode == TimestampMode::Clock24) return;
    _timestampRefresh.setSingleShot(true);
    const auto refreshTime = [this] {
        auto next = _rows;
        updateTimestamps(next);
        reconcile(next);
    };
    connect(&_timestampRefresh, &QTimer::timeout, this, refreshTime);
    auto* option = MLOptions::instance()->optionObject<bool>(
        THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
    connect(option, &MLOptionObject::changed, this, refreshTime);
}

QStringList TimelineModel::residentPostKeysBetween(qreal first, qreal last) const
{
    QStringList keys;
    if (!_source || !std::isfinite(first) || !std::isfinite(last))
        return keys;
    if (first > last)
        std::swap(first, last);
    for (const auto& row : _rows) {
        const int index = logicalIndex(row.key);
        if (index < 0 || !_source->isAuthoritativeRow(index)
            || !_residentMeasurements.contains(row.key)
            || row.top > last || row.top + _residentMeasurements.value(row.key) <= first)
            continue;
        const auto* post = _source->postAt(index);
        if (post && !post->isDeleted && post->id == row.key)
            keys.append(row.key);
    }
    return keys;
}

bool TimelineModel::relativeThreadTimestamps() const
{
    return _source && qobject_cast<const ThreadPostSource*>(_source->authoritativeSource())
        && MLOptions::instance()->value<bool>(
            THREAD_RELATIVE_TIMESTAMPS, THREAD_RELATIVE_TIMESTAMPS_DEFAULT);
}

TimelineModel::~TimelineModel()
{
    _statusWatch.reset();
    _leases.clear();
    // Tear down callbacks while the geometry and model are still alive.
    if (_source) {
        disconnect(_source, nullptr, this, nullptr);
        delete _source.data();
    }
}

void TimelineModel::setSource(AbstractPostSource* source, PostRepository* repository,
                                    const QString& loginUserId, const Storage* storage)
{
    if (_source == source && _repository == repository) {
        if (_loginUserId != loginUserId || _storage != storage) {
            _storage = storage;
            _loginUserId = loginUserId;
            scheduleRefresh();
        }
        return;
    }
    _sourceOpenTimer.invalidate();
    if (source && lcMobileTimeline().isDebugEnabled()) _sourceOpenTimer.start();
    _timestampRefresh.stop();
    _statusWatch.reset();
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
    _storage = storage;
    _pendingRanges.clear();
    _readingUpwards = false;
    _motion = {};
    _thumbDragging = false;
    _readRoots.clear();
    _threadRootId.clear();
    _serverUnreadCount = 0;
    _firstUnreadId.clear();
    _entryReadThroughId.clear();
    _unreadBoundaryPostId.clear();
    _unreadBoundaryEntryPending = true;
    _unreadStateKnown = false;
    _observedReadId.clear();
    _observedReadAt = 0;
    _observedTail = false;
    _restoreAnchor.reset();
    _lockedAnchor.reset();
    _manualUnreadGate.clear();
    _unreadEdgeShortcut.reset();
    _residentMeasurements.clear();
    _tail = true;
    _offset = 0;
    resetGeometry();
    endResetModel();
    if (source) {
        source->setParent(this);
        source->authoritativeSource()->setRecoveryDemand(true);
        connect(source, &AbstractPostSource::itemsInserted, this, [this](int first, int count) {
            insertGeometry(first, count);
        });
        connect(source, &AbstractPostSource::itemsRemoved, this, [this](int first, int count) {
            removeGeometry(first, count);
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
        connect(source, &AbstractPostSource::rangeRequestFinished, this, &TimelineModel::finishDemand);
        connect(source, &AbstractPostSource::beforeFirstRequestFinished, this, [this] {
            emit extentChanged(); // canLoadEarlier may change without a prepend.
            scheduleRefresh();
        });
        connect(source, &AbstractPostSource::seekTargetResolved, this, [this](int index, quint64 generation) {
            resolveSeekTarget(index, generation);
        });
        if (auto* outbox = qobject_cast<OutboxPostSource*>(source)) {
            connect(outbox, &OutboxPostSource::pendingPresentationChanged, this,
                    [this] { scheduleRefresh(); });
            connect(outbox, &OutboxPostSource::outgoingPostConfirmed, this, [this] {
                _unreadBoundaryEntryPending = false;
                if (_unreadBoundaryPostId.isEmpty()) return;
                _unreadBoundaryPostId.clear();
                scheduleRefresh();
            });
            connect(outbox, &OutboxPostSource::pendingPromoted, this,
                    [this](int index, const QString& pending, const QString& confirmed) {
                promoteRow(pending, confirmed, payloadAt(index));
            });
        }
    }
    jumpToEnd();
}

int TimelineModel::logicalCount() const
{
    return _source ? _source->itemCount() : 0;
}

std::optional<qint64> TimelineModel::offsetToReveal(const QString& key) const
{
    const int index = logicalIndex(key);
    if (index < 0 || index >= _geometry.size() || _height <= 0) return {};
    const auto top = _geometry.prefixHeight(index);
    // Always expose the header of a post taller than the viewport.
    const auto minimum = top + qMin(_height, _geometry.value(index)) - _height;
    return qBound<qint64>(0, qBound(minimum, _offset, top), _geometry.maximumOffset(_height));
}

int TimelineModel::logicalIndex(const QString& key) const
{
    return _source ? _source->indexOfPost(key) : -1;
}

bool TimelineModel::restoreSpecialAnchor()
{
    const auto& anchor = _restoreAnchor ? _restoreAnchor : _lockedAnchor;
    if (!anchor || !_source)
        return false;
    const int index = _source->indexOfPost(anchor->postId);
    if (index < 0 || index >= _geometry.size()) {
        // A pending cold target may still arrive; a lost lock cannot.
        if (!_restoreAnchor)
            _lockedAnchor.reset();
        return false;
    }
    _tail = false;
    const auto point = anchor->bottom ? LongListCore::SemanticAnchorPoint::ItemBottom
                                      : LongListCore::SemanticAnchorPoint::ItemCenter;
    _offset = qBound<qint64>(0, _geometry.lockedOffset(index, _height, 0, true,
                                                      point, anchor->fraction),
                            _geometry.maximumOffset(_height));
    if (_restoreAnchor && _height > 0 && _geometry.isMeasured(index)
        && _residentMeasurements.value(anchor->postId) == _geometry.value(index)
        && _source->isPostPositionAuthoritative(anchor->postId)) {
        _lockedAnchor = _restoreAnchor;
        _restoreAnchor.reset();
    }
    publishGeometry(_geometry.captureAnchor(_offset, false));
    return true;
}

std::optional<NavigationTabsModel::ViewportAnchor> TimelineModel::viewportBookmark() const
{
    if (!_source || _tail || _restoreAnchor || !_height || thumbDragging() || !seekTargetMeasured())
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

void TimelineModel::beginViewportRestore(const NavigationTabsModel::ViewportAnchor& anchor)
{
    if (anchor.isValid()) {
        _readingUpwards = false;
        cancelSeek();
        _lockedAnchor.reset();
        _restoreAnchor = anchor;
        emit edgeChanged();
    }
}

bool TimelineModel::adoptChannelContext(NavigationTabsModel::ViewportAnchor anchor,
                                             const QStringList& ids, bool oldest, bool newest,
                                        const std::function<void()>& unavailable)
{
    auto* source = this->source();
    auto* channelSource = source
        ? qobject_cast<ChannelPostSource*>(source->authoritativeSource()) : nullptr;
    if (!channelSource || ids.isEmpty()
        || !channelSource->adoptNavigationContext(anchor.postId, ids, oldest, newest))
        return false;

    // A membership/system post can exist in the raw source but be filtered
    // from the timeline. Prefer the next displayed post, then the
    // preceding one. Do not resolve the same already-loaded context again.
    if (source->ensurePostIndex(anchor.postId) < 0) {
        const int target = ids.indexOf(anchor.postId);
        QString replacement;
        for (int i = target + 1; i < ids.size(); ++i) {
            if (source->indexOfPost(ids.at(i)) >= 0) {
                replacement = ids.at(i);
                break;
            }
        }
        for (int i = target - 1; replacement.isEmpty() && i >= 0; --i) {
            if (source->indexOfPost(ids.at(i)) >= 0)
                replacement = ids.at(i);
        }
        if (replacement.isEmpty()) {
            beginViewportRestore(anchor);
            unavailable();
            return true;
        }
        anchor.postId = replacement;
    }
    beginViewportRestore(anchor);
    tryRestoreViewport(); // Geometry/measurement may complete on a later turn.
    return true;
}

void TimelineModel::resolveBookmark(BackendChannel& channel, const NavigationTabsModel::ViewportAnchor& anchor,
                                    int perSide, std::function<bool()> current, std::function<void()> unavailable)
{
    if (!anchor.isValid()) return;
    beginViewportRestore(anchor);
    tryRestoreViewport();
    if (!_source || !_repository || !_repository->online()
        || (_source->indexOfPost(anchor.postId) >= 0 && _source->isPostPositionAuthoritative(anchor.postId)))
        return;

    const QPointer<TimelineModel> guard(this);
    const QPointer<AbstractPostSource> bound(_source);
    const auto pending = [guard, bound, current, anchor] {
        return guard && bound && guard->source() == bound.data() && current()
            && guard->_restoreAnchor && guard->_restoreAnchor->postId == anchor.postId;
    };
    if (!_threadRootId.isEmpty()) {
        _repository->loadPost(anchor.postId,
            [guard, bound, pending, unavailable, anchor, channelId = channel.id, root = _threadRootId]
            (const PostRepository::PostResult& result) {
                if (!pending()) return;
                if (result.success && result.channelId == channelId
                    && (result.postId == root || result.rootId == root)
                    && bound->ensurePostIndex(anchor.postId) >= 0 && guard->tryRestoreViewport())
                    return;
                unavailable();
            });
        return;
    }
    _repository->loadChannelAround(channel, anchor.postId,
        [guard, pending, unavailable, anchor](const PostRepository::Context& context) {
            if (!pending()) return;
            if (context.success && guard->adoptChannelContext(anchor, context.postIds,
                    context.reachedOldest, context.reachedNewest, unavailable))
                return;
            unavailable();
        }, true, perSide);
}

bool TimelineModel::tryRestoreViewport()
{
    return _restoreAnchor && restoreSpecialAnchor();
}

void TimelineModel::cancelViewportRestore()
{
    cancelSeek();
    _lockedAnchor.reset();
    if (_restoreAnchor) {
        _restoreAnchor.reset();
        emit edgeChanged();
        // A cancelled unresolved bookmark may have deferred the first range.
        scheduleRefresh();
    }
}

TimelineModel::ReadCheckpoint TimelineModel::readCheckpoint(bool requireNextPost) const
{
    if (!_source || _manualUnreadGate.active() || _restoreAnchor || thumbDragging()
        || !seekTargetMeasured() || _observedReadId.isEmpty())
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

quint64 TimelineModel::observedAuthoritativeTailAt() const
{
    if (!_source || _observedReadId.isEmpty() || _manualUnreadGate.active() || _restoreAnchor)
        return 0;
    const int tail = _source->authoritativeItemCount() - 1;
    return tail >= 0 && _source->isAuthoritativeRow(tail)
        && _source->postIdAt(tail) == _observedReadId
        && _source->isPostPositionAuthoritative(_observedReadId) ? _observedReadAt : 0;
}

void TimelineModel::jumpToEnd()
{
    cancelViewportRestore();
    _readingUpwards = false;
    _tail = true;
    publishGeometry({LongListCore::ViewAnchor::Bottom, -1, 0});
}

quint64 TimelineModel::unreadCount() const
{
    return _source ? _source->unreadCountAfter(_serverUnreadCount, _observedReadId, _readRoots) : 0;
}

void TimelineModel::setUnreadState(quint64 count, const QString& firstUnreadId, const QString& readThroughId,
                                         const QHash<QString, quint64>& readRoots)
{
    const bool changed = _serverUnreadCount != count || _firstUnreadId != firstUnreadId || _readRoots != readRoots;
    _readRoots = readRoots;
    _serverUnreadCount = count;
    _firstUnreadId = firstUnreadId;
    _entryReadThroughId = readThroughId;
    _unreadStateKnown = true;
    if (captureUnreadEntryBoundary())
        scheduleRefresh();
    if (changed)
        emit edgeChanged();
}

bool TimelineModel::captureUnreadEntryBoundary()
{
    if (!_unreadStateKnown || !_unreadBoundaryEntryPending || !_source)
        return false;
    const auto count = _source->unreadCountAfter(_serverUnreadCount, _entryReadThroughId);
    if (!count) {
        _unreadBoundaryEntryPending = false;
        return false;
    }
    const int index = _source->firstUnreadIndex(count, _entryReadThroughId, _firstUnreadId, _readRoots);
    if (index < 0 || !_source->isAuthoritativeRow(index))
        return false;
    const auto id = _source->postIdAt(index);
    if (id.isEmpty() || !_source->isPostPositionAuthoritative(id))
        return false;
    _unreadBoundaryPostId = id;
    _unreadBoundaryEntryPending = false;
    return true;
}

void TimelineModel::resetReadObservation(const QString& manualUnreadPostId, bool preserveManualGate, bool confirmed)
{
    _observedReadId.clear();
    _observedReadAt = 0;
    _observedTail = false;
    _unreadEdgeShortcut.reset();
    if (confirmed && !manualUnreadPostId.isEmpty()) {
        _unreadBoundaryPostId = manualUnreadPostId;
        _unreadBoundaryEntryPending = false;
        scheduleRefresh();
    }
    if (!preserveManualGate) {
        const int index = _source ? _source->indexOfPost(manualUnreadPostId) : -1;
        _manualUnreadGate.markUnread(manualUnreadPostId,
                                    index >= 0 && lowerEdgeVisible(manualUnreadPostId, index));
    }
    emit edgeChanged();
}

int TimelineModel::firstUnreadEdgeIndex() const
{
    return _source ? _source->firstUnreadIndex(_source->unreadCountAfter(_serverUnreadCount, _observedReadId),
        _observedReadId, _firstUnreadId, _readRoots) : -1;
}

void TimelineModel::jumpToUnreadOrEnd()
{
    cancelViewportRestore();
    const int first = firstUnreadEdgeIndex();
    if (first < 0 || first >= _geometry.size())
        return jumpToEnd();

    const UnreadEdgeShortcut::Target target{first, _source->postIdAt(first)};
    const auto alignment = _unreadEdgeShortcut.press(*_source, target,
        {_geometry.isMeasured(first) ? _geometry.value(first) : 0,
         bool(measuredVisibility(target.id, first) & LongListCore::Body)},
        _height, _manualUnreadGate.active());
    if (!alignment)
        return jumpToEnd();

    _readingUpwards = false;
    _tail = false;
    const auto desired = _geometry.alignedOffset(first, *alignment, _offset, _height);
    _offset = qBound<qint64>(0, desired, _geometry.maximumOffset(_height));
    publishGeometry(_geometry.captureAnchor(_offset, false));
}

unsigned TimelineModel::measuredVisibility(const QString& key, int index) const
{
    if (!_source || index < 0 || index >= _geometry.size()
        || !_source->isAvailable(index) || !_geometry.isMeasured(index)
        || _residentMeasurements.value(key, 0) != _geometry.value(index))
        return 0;
    const auto top = _geometry.prefixHeight(index);
    // A geometry transaction can publish the new offset before the delegate
    // positions are reconciled. Do not read from that intermediate state.
    const auto row = std::find_if(_rows.cbegin(), _rows.cend(),
        [&key](const Row& item) { return item.key == key; });
    return row != _rows.cend() && row->top == top
        ? LongListCore::visibility(top - _offset, _geometry.value(index), _height) : 0;
}

bool TimelineModel::visibleLayoutReady() const
{
    if (!_source || _height <= 0 || _width <= 0 || layoutPending() || _restoreAnchor
        || thumbDragging() || !seekTargetMeasured() || _geometry.size() != _source->itemCount())
        return false;
    const auto range = _geometry.visibleRange(_offset, _height);
    if (!range.isValid() || range.count() > _rows.size()) return false;
    for (int i = range.first; i <= range.last; ++i) {
        const auto key = _source->postIdAt(i);
        if (key.isEmpty() || _source->indexOfPost(key) != i || !measuredVisibility(key, i))
            return false;
    }
    return true;
}

void TimelineModel::observeVisibleEdges(bool active)
{
    if (!active || !_source || _height <= 0 || _restoreAnchor || thumbDragging() || !seekTargetMeasured())
        return;
    if (captureUnreadEntryBoundary())
        scheduleRefresh();
    QVector<int> indices;
    indices.reserve(_rows.size());
    for (const auto& row : _rows) {
        const int index = _source->indexOfPost(row.key);
        if (index >= 0)
            indices.append(index);
    }
    const auto visibleEdge = [this](int row) {
        const auto id = _source->postIdAt(row);
        return _source->isPostPositionAuthoritative(id) && lowerEdgeVisible(id, row);
    };
    int index = -1;
    const BackendPost* newest = _source->newestAuthoritativePost(indices, visibleEdge, index);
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
    // The newest row can be a reply, including when scrolling back to the root.
    bool rootVisible = false;
    if (!_threadRootId.isEmpty()) {
        const int row = _source->indexOfPost(_threadRootId);
        rootVisible = row >= 0 && _source->isAuthoritativeRow(row)
            && _source->isPostPositionAuthoritative(_threadRootId)
            && lowerEdgeVisible(_threadRootId, row);
        if (rootVisible)
            emit visibleRootObserved(_threadRootId);
    }
    if (_readReceipts) {
        for (int row : indices) {
            if (!_source->isAuthoritativeRow(row)) continue;
            const auto* visible = _source->postAt(row);
            if (visible && _source->isPostPositionAuthoritative(visible->id)
                && lowerEdgeVisible(visible->id, row))
                _readReceipts->observeRead(*visible);
        }
    }
    const int first = firstUnreadEdgeIndex();
    _unreadEdgeShortcut.observeFirstUnread(*_source, first, index,
        first >= 0 && lowerEdgeVisible(_source->postIdAt(first), first));
    const bool tail = index == _source->authoritativeItemCount() - 1;
    // A zero scroll range alone does not establish tail intent. Release a
    // restored thread anchor only when the entire thread actually fits,
    // including every measured row between the root and the last reply.
    if (tail && _lockedAnchor && !_tail && _offset == _geometry.maximumOffset(_height)) {
        const bool fittingThread = rootVisible && indices.size() == _source->itemCount()
            && _source->authoritativeItemCount() == _source->itemCount()
            && std::all_of(indices.cbegin(), indices.cend(), visibleEdge);
        if (_offset > 0 || fittingThread) {
            _lockedAnchor.reset();
            _tail = true;
            emit edgeChanged();
        }
    }
    if (_sourceOpenTimer.isValid()) {
        qCDebug(lcMobileTimeline) << "FIRST_MEASURED_VISIBLE" << "elapsedMs=" << _sourceOpenTimer.elapsed()
            << "thread=" << !_threadRootId.isEmpty() << "rootVisible=" << rootVisible
            << "tail=" << tail << "atTail=" << atTail();
        _sourceOpenTimer.invalidate();
    }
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

ScrollMomentum::Plan TimelineModel::scrollPlan() const
{
    return _motion.plan(_height, _geometry.visibleRange(_offset, _height).count());
}

int TimelineModel::updateMotion(double velocity, double deceleration)
{
    const int visible = _geometry.visibleRange(_offset, _height).count();
    const auto now = ScrollMomentum::nowMs();
    const auto previous = _motion.plan(_height, visible, now);
    if (thumbDragging() || _geometry.hasSeek() || _restoreAnchor)
        velocity = 0;
    else if (velocity != 0)
        _readingUpwards = velocity < 0;
    _motion.observe(velocity, deceleration, now);
    const auto next = _motion.plan(_height, visible, now);
    if (next.screens > 1 && (next.direction != previous.direction || next.screens > previous.screens)) {
        _geometry.invalidateViewportSync();
        scheduleRefresh(Refresh::Viewport);
    }
    return next.direction < 0 ? next.screens : 1;
}

void TimelineModel::loadEarlier()
{
    if (canLoadEarlier() && !thumbDragging()) {
        // The authoritative source owns the in-flight before-first guard.
        // An adapter flag tied to rangeRequestFinished can stick forever.
        _tail = false;
        emit edgeChanged();
        const auto plan = scrollPlan();
        _source->authoritativeSource()->requestEarlier(plan.direction < 0 ? plan.rows : 10);
    }
}

void TimelineModel::retryDemand()
{
    _geometry.invalidateViewportSync();
    scheduleRefresh();
}

void TimelineModel::bindReadReceipts(ReadReceiptService* service)
{
    if (_readReceipts == service) return;
    disconnect(_receiptConnection);
    _readReceipts = service;
    if (service)
        _receiptConnection = connect(service, &ReadReceiptService::changed, this,
            [this](const QString&) { scheduleRefresh(); });
    scheduleRefresh();
}

const BackendPost* TimelineModel::actionablePost(const QString& key, const QString& channelId) const
{
    const auto* source = this->source();
    if (!source || key.isEmpty())
        return nullptr;
    const int index = source->indexOfPost(key);
    if (index < 0 || !source->isAuthoritativeRow(index) || !source->isAvailable(index))
        return nullptr;
    const auto* post = source->postAt(index);
    // hidden is a main-channel topology flag, not an action restriction.
    // Replies are actionable in their own thread and never in another one.
    if (!post || post->id != key || post->channel_id != channelId || post->isDeleted)
        return nullptr;
    if (_threadRootId.isEmpty() ? !post->root_id.isEmpty()
                         : (post->id != _threadRootId && post->root_id != _threadRootId))
        return nullptr;
    return post;
}

void TimelineModel::contentChanged()
{
    scheduleRefresh();
}

QVariantMap TimelineModel::postPayload(const BackendPost& body, const QString& loginUserId,
                                             const Storage* storage)
{
    const auto* post = &body;
    const auto* postAuthor = post->author ? post->author.data()
        : storage ? storage->getUserById(post->user_id) : nullptr;
    QString text = post->isDeleted ? tr("Message deleted") : post->message;
    QVariantList media;
    QVariantList attachments;
    if (!post->isDeleted) {
        int fileNumber = 0;
        for (const auto& file : post->files) {
            const auto kind = file.mediaKind();
            const bool video = kind == BackendFile::MediaKind::Video;
            const bool image = !video && file.mimeType.startsWith(QLatin1String("image/"), Qt::CaseInsensitive);
            const bool audio = kind == BackendFile::MediaKind::Audio;
            QVariantMap item{{QStringLiteral("fileNumber"), ++fileNumber},
                             {QStringLiteral("id"), file.id}, {QStringLiteral("name"), file.name},
                             {QStringLiteral("size"), qulonglong(file.size)},
                             {QStringLiteral("mimeType"), file.mimeType},
                             {QStringLiteral("audio"), audio}};
            if (!file.id.isEmpty() && (image || video)) {
                item.insert(QStringLiteral("width"), file.imageSize.width());
                item.insert(QStringLiteral("height"), file.imageSize.height());
                item.insert(QStringLiteral("video"), video);
                item.insert(QStringLiteral("allowOriginal"),
                    image && file.mimeType.compare(QLatin1String("image/svg+xml"), Qt::CaseInsensitive) != 0
                    && file.extension.compare(QLatin1String("svg"), Qt::CaseInsensitive) != 0
                    && file.extension.compare(QLatin1String("svgz"), Qt::CaseInsensitive) != 0);
                media.append(item);
            } else {
                attachments.append(item);
            }
        }
    }
    QVariantMap quote;
    QVariantList previews;
    QString forwarded;
    if (!post->isDeleted) {
        const auto replyId = post->props.toObject().value(QString::fromLatin1(PostProps::ReplyToPostId)).toString();
        if (!replyId.isEmpty() && replyId != post->id) {
            const auto fallback = QuotedReplyFormat::parseFallback(text, replyId);
            QString author = fallback.valid ? fallback.author : QString();
            QString excerpt = fallback.valid ? fallback.text : QString();
            if (fallback.valid)
                text = fallback.body;
            // Read a resident body only. No unbounded network requests for
            // off-screen or missing quote targets.
            if (const auto* channel = storage ? storage->getChannelById(post->channel_id) : nullptr) {
                if (const auto* target = channel->postIdToPost.value(replyId, nullptr)) {
                    if (target->isDeleted || target->hidden) {
                        author.clear();
                        excerpt = tr("Message unavailable");
                    } else {
                        author = target->getDisplayAuthorName();
                        excerpt = QuotedReplyFormat::compactText(
                            QuotedReplyFormat::stripFallback(target->message), !target->files.empty());
                    }
                }
            }
            quote = {{QStringLiteral("id"), replyId},
                {QStringLiteral("title"), author.isEmpty() ? tr("Quoted reply") : author},
                {QStringLiteral("text"), excerpt.isEmpty() ? tr("Message reference") : excerpt}};
        }
        const auto copy = forwardedCopyInfo(post->props);
        if (copy.isForwarded) {
            const auto* author = storage ? storage->getUserById(copy.originalAuthorId) : nullptr;
            const auto name = author ? author->getDisplayName() : QString();
            forwarded = name.isEmpty() ? tr("Forwarded message") : tr("Forwarded from %1").arg(name);
        }
        for (const auto& preview : authorizedPermalinkPreviews(post->embeds, post->message)) {
            const auto* author = storage ? storage->getUserById(preview.post.value(QStringLiteral("user_id")).toString()) : nullptr;
            QString title = author ? author->getDisplayName() : QString();
            if (title.isEmpty())
                title = preview.post.value(QStringLiteral("props")).toObject()
                    .value(QStringLiteral("override_username")).toString();
            if (title.isEmpty())
                title = tr("Message");
            if (!preview.channelName.isEmpty())
                title += QStringLiteral(" · ") + preview.channelName;
            const bool files = !preview.post.value(QStringLiteral("file_ids")).toArray().isEmpty()
                || !preview.post.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("files")).toArray().isEmpty();
            const auto excerpt = QuotedReplyFormat::compactText(
                preview.post.value(QStringLiteral("message")).toString(), files);
            previews.append(QVariantMap{{QStringLiteral("id"), preview.postId},
                {QStringLiteral("title"), title}, {QStringLiteral("text"), excerpt}});
        }
        text = textWithPermalinkPreview(text, post->embeds);
    }
    QVariantList reactions;
    if (!post->isDeleted) {
        for (const auto& reaction : post->reactions) {
            if (reaction.second.isEmpty())
                continue;
            QStringList readers;
            for (const auto& userId : reaction.second) {
                const auto* user = storage ? storage->getUserById(userId) : nullptr;
                readers.append(user ? user->getDisplayName() : tr("Unknown user"));
            }
            reactions.append(QVariantMap{{QStringLiteral("name"), reaction.first},
                {QStringLiteral("count"), int(reaction.second.size())},
                {QStringLiteral("readers"), readers},
                {QStringLiteral("mine"), !loginUserId.isEmpty() && reaction.second.contains(loginUserId)}});
        }
    }
    const auto meeting = KTalkService::meeting(body);
    return {{QStringLiteral("message"), text},
            {QStringLiteral("channel"), post->channel_id},
            {QStringLiteral("ktalk"), !meeting.link.isEmpty()
                ? QVariantMap{{QStringLiteral("link"), meeting.link.toString()},
                              {QStringLiteral("topic"), meeting.topic},
                              {QStringLiteral("id"), meeting.id},
                              {QStringLiteral("personal"), meeting.personal}} : QVariantMap{}},
            {QStringLiteral("media"), media},
            {QStringLiteral("attachments"), attachments},
            {QStringLiteral("quote"), quote}, {QStringLiteral("previews"), previews},
            {QStringLiteral("forwarded"), forwarded},
            {QStringLiteral("reactions"), reactions},
            {QStringLiteral("reactionAvailable"), !post->isDeleted},
            {QStringLiteral("structured"), post->isDeleted || post->poll
                || (post->type == QLatin1String("custom_calls") && !post->message.isEmpty())
                ? QVariantList{} : structuredPostCards(post->props.toObject())},
            {QStringLiteral("call"), !post->isDeleted && post->type == QLatin1String("custom_calls")
                ? QVariantMap{{QStringLiteral("ended"), post->props.toObject().value(QStringLiteral("end_at")).toVariant().toLongLong() > 0}}
                : QVariantMap{}},
            {QStringLiteral("poll"), !post->isDeleted && post->poll
                ? pollCard(*post->poll) : QVariantMap{}},
            {QStringLiteral("threadAvailable"), !post->isDeleted && post->root_id.isEmpty()},
            {QStringLiteral("replyCount"), int(std::clamp<int64_t>(post->reply_count, 0, 2147483647))},
            {QStringLiteral("author"), !post->author && postAuthor && post->getDisplayAuthorName() == post->user_id
                 ? postAuthor->getDisplayName() : post->getDisplayAuthorName()},
            {QStringLiteral("authorId"), post->user_id},
            {QStringLiteral("authorStatusName"), postAuthor ? UserCustomStatus::name(*postAuthor) : QString()},
            {QStringLiteral("authorStatusText"), postAuthor ? UserCustomStatus::text(*postAuthor) : QString()},
            {QStringLiteral("avatarDigest"), post->author ? post->author->avatar.contentDigest() : QString()},
            {QStringLiteral("outgoing"), post->isOwnPost()},
            {QStringLiteral("timestamp"), PostTimestampPresentation::absoluteTime(static_cast<qint64>(post->create_at))},
            {QStringLiteral("fullTimestamp"), PostTimestampPresentation::fullTimestamp(static_cast<qint64>(post->create_at))},

            {QStringLiteral("priority"), post->isDeleted ? QString{} : post->priority},
            {QStringLiteral("edited"), !post->isDeleted && post->edit_at != 0}};
}

QVariantMap TimelineModel::payloadAt(int index) const
{
    const auto* post = _source ? _source->postAt(index) : nullptr;
    if (!post)
        return {};
    auto result = postPayload(*post, _loginUserId, _storage);
    result.insert(QStringLiteral("unreadBoundary"), !_unreadBoundaryPostId.isEmpty()
                  && post->id == _unreadBoundaryPostId && _source->isAuthoritativeRow(index));
    if (_source->isAuthoritativeRow(index) && post->isOwnPost() && ReadReceiptService::eligible(*post)) {
        if (_readReceipts) _readReceipts->watchOwn(*post);
        result.insert(QStringLiteral("receipt"), _readReceipts ? _readReceipts->status(*post) : 1);
        QStringList names;
        if (_readReceipts && _storage) {
            for (const auto& reader : _readReceipts->readers(*post))
                names.append(_storage->getUserDisplayNameByUserId(reader));
        }
        result.insert(QStringLiteral("receiptReaders"), names);
    }
    if (_timestampMode == TimestampMode::Clock24)
        result.insert(QStringLiteral("timestamp"), QDateTime::fromMSecsSinceEpoch(
            static_cast<qint64>(post->create_at)).toString(QStringLiteral("HH:mm")));
    else if (relativeThreadTimestamps())
        result.insert(QStringLiteral("timestamp"),
            PostTimestampPresentation::threadRelativeTime(static_cast<qint64>(post->create_at)));
    QString delivery;
    bool failed = false;
    if (const auto* outbox = qobject_cast<const OutboxPostSource*>(_source.data())) {
        if (const auto* pending = outbox->pendingPostAt(index)) {
            delivery = PendingPostService::stateText(pending->state, pending->attemptCount,
                pending->interveningPostCount, pending->failureText);
            QVariantMap labels;
            QHash<QString, int> progress;
            const auto uploadLabels = outbox->pendingAttachmentLabels(index, &progress);
            QVariantMap progressValues;
            for (auto it = progress.cbegin(); it != progress.cend(); ++it)
                progressValues.insert(it.key(), it.value());
            result.insert(QStringLiteral("uploadProgress"), progressValues);
            for (auto it = uploadLabels.cbegin(); it != uploadLabels.cend(); ++it)
                labels.insert(it.key(), it.value());
            result.insert(QStringLiteral("uploadLabels"), labels);
            failed = pending->state == PendingPostState::Failed
                || pending->state == PendingPostState::Blocked;
        }
    }
    result.insert(QStringLiteral("delivery"), delivery);
    result.insert(QStringLiteral("failed"), failed);
    result.insert(QStringLiteral("threadAvailable"),
                  _source->isAuthoritativeRow(index) && result.value(QStringLiteral("threadAvailable")).toBool());
    result.insert(QStringLiteral("reactionAvailable"),
                  _source->isAuthoritativeRow(index) && result.value(QStringLiteral("reactionAvailable")).toBool());
    return result;
}

void TimelineModel::demandCoordinatesChanged()
{
    ++_demandEpoch;
    _geometry.clearPendingRequests();
    _geometry.invalidateViewportSync();
    _geometry.takeAvailabilityProgress();
}

void TimelineModel::seekStarted()
{
    _motion.stop();
    _restoreAnchor.reset();
    _lockedAnchor.reset();
    emit edgeChanged();
}

bool TimelineModel::hasCurrentDemand() const
{
    return std::any_of(_pendingRanges.cbegin(), _pendingRanges.cend(),
        [this](const PendingRange& entry) { return entry.epoch == _demandEpoch; });
}

void TimelineModel::finishDemand(int first, int last)
{
    const auto it = std::find_if(_pendingRanges.begin(), _pendingRanges.end(),
        [first, last](const PendingRange& entry) {
            return entry.range.first == first && entry.range.last == last;
        });
    if (it != _pendingRanges.end()) {
        const bool current = it->epoch == _demandEpoch;
        if (current && _source && first >= 0 && last < _geometry.size()
            && (_source->isAvailable(first) || _source->isAvailable(last)))
            _motion.recordLatency(ScrollMomentum::nowMs() - it->started);
        _pendingRanges.erase(it);
        if (current) {
            _geometry.clearPendingRequest(first, last);
            if (_geometry.shouldSyncAfterCompletion(desiredRange()))
                _geometry.invalidateViewportSync();
        }
    }
    // A superseded response may free a transport slot but cannot clear
    // another generation's pending range or restore its navigation target.
    scheduleRefresh();
}

void TimelineModel::updateTimestamps(QVector<Row>& rows)
{
    if (_timestampMode == TimestampMode::Clock24) return;
    _timestampRefresh.stop();
    if (!_source || !qobject_cast<const ThreadPostSource*>(_source->authoritativeSource()))
        return;

    const bool relative = relativeThreadTimestamps();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    int refreshInterval = 0;
    for (auto& row : rows) {
        const auto* body = _source->postAt(_source->indexOfPost(row.key));
        if (!body)
            continue;
        const auto created = static_cast<qint64>(body->create_at);
        const auto timestamp = relative
            ? PostTimestampPresentation::threadRelativeTime(created, now)
            : PostTimestampPresentation::absoluteTime(created);
        if (row.payload.value(QStringLiteral("timestamp")).toString() != timestamp)
            row.payload.insert(QStringLiteral("timestamp"), timestamp);
        if (relative) {
            const int interval = PostTimestampPresentation::threadRefreshIntervalMs(created, now);
            refreshInterval = refreshInterval ? qMin(refreshInterval, interval) : interval;
        }
    }
    if (refreshInterval)
        _timestampRefresh.start(refreshInterval);
}

void TimelineModel::refresh(Refresh scope)
{
    if (!_source || !_height || !_width) {
        _timestampRefresh.stop();
        _statusWatch.reset();
        _leases.clear();
        reconcile({});
        return;
    }
    if (_geometry.size() != _source->itemCount()) {
        remapGeometry();
        return;
    }
    if (_restoreAnchor && _source->indexOfPost(_restoreAnchor->postId) < 0) {
        // A cold bookmark is being resolved by the controller. The default
        // offset is still the tail, not the requested history. Do not create
        // delegates or dispatch viewport demand against that unrelated range.
        // rangeAvailable resumes placement; explicit navigation cancels it.
        return;
    }
    QElapsedTimer elapsed;
    if (lcMobileTimeline().isDebugEnabled()) elapsed.start();
    if (captureUnreadEntryBoundary())
        scope = Refresh::Full;
    const auto desired = desiredRange();
    // Scroll-only work can share the existing maps. Any content, identity
    // or source notification queues a full projection, even in the same turn.
    QHash<QString, QVariantMap> retained;
    if (scope == Refresh::Viewport) {
        retained.reserve(_rows.size());
        for (const auto& row : std::as_const(_rows))
            retained.insert(row.key, row.payload);
    }
    QVector<Row> next;
    next.reserve(_rows.size());
    int rebuilt = 0;
    bool availabilityChanged = false;
    if (desired.isValid()) {
        for (int i : materializationIndices(desired)) {
            const bool ready = _source->isAvailable(i);
            if (ready != _geometry.isAvailable(i)) {
                _geometry.setAvailable(i, ready);
                availabilityChanged = true;
            }
            if (!ready)
                continue;
            const QString id = _source->postIdAt(i);
            if (id.isEmpty())
                continue;
            auto payload = retained.value(id);
            if (payload.isEmpty()) {
                payload = payloadAt(i);
                ++rebuilt;
            }
            if (!payload.isEmpty())
                next.append({id, _geometry.prefixHeight(i), std::move(payload)});
        }
    }
    if (availabilityChanged)
        _geometry.invalidateViewportSync();
    if (scope == Refresh::Viewport && !rebuilt && next.size() == _rows.size()) {
        // Same ordered identities. Keep leases, watches and the running
        // timestamp timer intact, but still prefetch beyond the visible rows.
        syncDemand(desired);
        return;
    }
    const qint64 payloadMs = elapsed.isValid() ? elapsed.elapsed() : 0;
    // Keep only bodies represented by resident delegates leased. This lets
    // the shared cache evict cold history and revalidate visible bodies.
    QSet<QString> resident;
    QSet<const BackendUser*> authors;
    for (const auto& row : next) {
        resident.insert(row.key);
        const auto* body = _source->postAt(_source->indexOfPost(row.key));
        if (!body)
            continue;
        const auto* author = body->author ? body->author.data()
            : _storage ? _storage->getUserById(body->user_id) : nullptr;
        if (author) authors.insert(author);
        if (!_repository)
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
    _statusWatch.update(authors, [this] { scheduleRefresh(); }, false);
    updateTimestamps(next);
    const qint64 preparedMs = elapsed.isValid() ? elapsed.elapsed() : 0;
    reconcile(next);
    const qint64 totalMs = elapsed.isValid() ? elapsed.elapsed() : 0;
    qCDebug(lcMobileTimeline) << "REFRESH" << desired.first << desired.last
        << "resident=" << next.size() << "rebuilt=" << rebuilt << "payloadMs=" << payloadMs
        << "prepareMs=" << preparedMs - payloadMs
        << "reconcileMs=" << totalMs - preparedMs << "elapsedMs=" << totalMs;
    syncDemand(desired);
}

void TimelineModel::syncDemand(const LongListCore::Range& desired)
{
    // Quick reports height hints synchronously during reconciliation, but
    // commits them as a batch on the next event-loop turn. Recompute demand
    // after that transaction instead of fetching against obsolete estimates.
    if (measurementsPending() || desired != desiredRange()) {
        scheduleRefresh(Refresh::Viewport);
        return;
    }
    if (!thumbDragging() && !hasCurrentDemand() && _pendingRanges.size() < MaxPendingRanges
        && desired.isValid() && _geometry.needsViewportSync(desired)) {
        auto demand = desired;
        if (!_restoreAnchor && !_geometry.hasSeek()) {
            demand = ScrollMomentum::demand(desired, _geometry.visibleRange(_offset, _height),
                _geometry.size(), scrollPlan(), [this, desired](int i) {
                    if (desired.contains(i))
                        return _geometry.isAvailable(i);
                    const bool ready = _source->isAvailable(i);
                    _geometry.setAvailable(i, ready, false);
                    return ready;
                });
        }
        const auto missing = _geometry.takeMissingRange(demand);
        if (missing.isValid()) {
            // The source completion contract has exact coordinates, not a
            // request ID. Never dispatch identical coordinates concurrently.
            const bool duplicate = std::any_of(_pendingRanges.cbegin(), _pendingRanges.cend(),
                [&missing](const PendingRange& entry) { return entry.range == missing; });
            if (duplicate) {
                _geometry.clearPendingRequest(missing.first, missing.last);
                return;
            }
            _geometry.noteViewportSync(desired);
            _pendingRanges.append({missing, _demandEpoch, ScrollMomentum::nowMs()});
            const auto reason = _geometry.hasSeek() ? AbstractPostSource::RequestReason::Seek
                : _restoreAnchor ? AbstractPostSource::RequestReason::EnsureVisible
                                 : AbstractPostSource::RequestReason::Scroll;
            _source->requestRange(missing.first, missing.last, reason,
                _geometry.hasSeek() ? _geometry.seekGeneration() : 0);
        } else {
            _geometry.noteViewportSync(desired);
        }
    }
}

} // namespace Mattermost
