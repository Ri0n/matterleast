#include "ChannelPostSource.h"

#include "ChannelGapReconciliation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include <QLoggingCategory>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"

namespace Mattermost {

namespace {

Q_LOGGING_CATEGORY(lcTimelineChannel, "mattermost.timeline.channel", QtWarningMsg)

QVector<BackendPost*> cachedRootPosts(const BackendChannel& channel)
{
    QVector<BackendPost*> result;
    result.reserve(static_cast<int>(channel.posts.size()));
    for (const auto& handle : channel.posts) {
        const BackendPost& post = *handle;
        if (!post.hidden && post.root_id.isEmpty() && !post.isDeleted && post.delete_at == 0) {
            result.push_back(channel.postIdToPost.value(post.id, nullptr));
        }
    }
    std::sort(result.begin(), result.end(), [](const BackendPost* lhs, const BackendPost* rhs) {
        if (!lhs || !rhs) {
            return lhs != nullptr;
        }
        if (lhs->create_at != rhs->create_at) {
            return lhs->create_at < rhs->create_at;
        }
        return lhs->id < rhs->id;
    });
    result.erase(std::remove(result.begin(), result.end(), nullptr), result.end());
    return result;
}

QStringList uniqueChronological(const QStringList& ids)
{
    QStringList result;
    result.reserve(ids.size());
    QSet<QString> seen;
    for (const QString& id : ids) {
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        seen.insert(id);
        result.push_back(id);
    }
    return result;
}

} // namespace

ChannelPostSource::ChannelPostSource(PostRepository& repository,
                                     BackendChannel& channelInstance,
                                     QObject* parent)
    : IndexedPostSource(channelInstance, parent)
    , repository_(repository)
    , hasRootCountEstimate(channelInstance.has_total_msg_count_root)
{
    bindTypingContext({});
    if (hasRootCountEstimate) {
        // A zero message counter is still only an estimate: a channel may
        // contain count-excluded system roots. Keep one unavailable bootstrap
        // slot so LongList requests page zero and lets /posts prove empty vs.
        // non-empty history. An actually empty channel immediately reconciles
        // back to zero.
        postIds.resize(std::max(1, currentLogicalCount()));
        seedCachedPosts();
    } else {
        // Without total_msg_count_root there is no honest absolute oldest->newest
        // coordinate system yet. Start with at most a provably newest cached root
        // and discover older real rows with cursor requests + logical prepends.
        moreBeforeFirst = true;
        seedUnknownNewestPost();
        QTimer::singleShot(0, this, [this] {
            requestBeforeFirst(RequestReason::Initial, 0);
        });
    }

    connect(&channel, &BackendChannel::onNewPost, this,
            [this](BackendPost& post) { appendLivePost(post); });

    // Cold channels deliberately receive WebSocket posts as transient objects
    // so inactive timelines do not defeat the resident-body memory policy.
    // This source, however, can outlive its ChatArea activation and still owns
    // the semantic timeline. Remember a transient root identity at the newest
    // edge so reactivation cannot mistake an old cache tail for current state.
    // The row remains unavailable until PostRepository rehydrates its body.
    connect(&repository_, &PostRepository::channelPostObserved, this,
            [this](BackendChannel& eventChannel, const BackendPost& post) {
        if (&eventChannel != &channel
            || channel.postIdToPost.contains(post.id)) {
            return;
        }
        appendTransientPost(post);
    });
    connect(&channel, &BackendChannel::onPostDeleted, this,
            [this](const QString& postId) {
        const BackendPost* deletedPost = channel.postIdToPost.value(postId, nullptr);
        const bool removeLikeOfficialClient = deletedPost
            && deletedPost->isOwnPost()
            && deletedPost->root_id.isEmpty()
            && !deletedPost->hidden;

        if (!deletedPost || removeLikeOfficialClient) {
            retireDeletedPost(postId);
        }
        // A remote deletion with a resident body remains a tombstone. When
        // that body is evicted, remove its logical slot rather than leaving
        // an unavailable row that /posts can never rehydrate.
    });
    connect(&channel, &BackendChannel::onDeletedPostBodyEvicted,
            this, &ChannelPostSource::retireDeletedPost);
    connect(&channel, &BackendChannel::onNewPosts, this,
            [this](const ChannelNewPosts&) {
        if (!hasRootCountEstimate) {
            return;
        }
        resizeLogicalTail(currentLogicalCount());
    });

    if (hasRootCountEstimate) {
        QTimer::singleShot(0, this, [this] { hydrateCachedTail(); });
    }

    // WebSocket replay does not refresh every HTTP-backed timeline projection.
    // The source knows the current logical viewport and already has
    // a safe, bounded page-zero reconciliation path; reuse it without opening
    // inactive channels or shifting the user's scroll position.
    connect(&repository_, &PostRepository::timelineRecoveryRequested,
            this, &AbstractPostSource::requestRecovery);
}

int ChannelPostSource::ensurePostIndex(const QString& postId)
{
    // A cached semantic target is not enough to manufacture adjacency. Random
    // navigation must first adopt a bounded server context so the target cannot
    // be overwritten by an absolute page derived from a guessed index.
    return indexOfPost(postId);
}

bool ChannelPostSource::adoptNavigationContext(const QString& targetPostId,
                                               const QStringList& chronologicalIds,
                                               bool reachedOldest,
                                               bool reachedNewest)
{
    if (!hasRootCountEstimate || postIds.isEmpty() || targetPostId.isEmpty()) {
        return indexOfPost(targetPostId) >= 0;
    }

    QStringList validIds;
    validIds.reserve(chronologicalIds.size());
    QSet<QString> seen;
    for (const QString& id : chronologicalIds) {
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        BackendPost* post = channel.postIdToPost.value(id, nullptr);
        if (!post || post->hidden || !post->root_id.isEmpty()) {
            continue;
        }
        seen.insert(id);
        validIds.push_back(id);
    }

    const int targetOffset = validIds.indexOf(targetPostId);
    if (targetOffset < 0) {
        return false;
    }

    // Determine exact placement from the entire fetched context, including
    // authoritative overlaps beyond the immediate target neighbourhood.
    const int validCount = static_cast<int>(validIds.size());
    const int logicalCount = static_cast<int>(postIds.size());
    bool fullExact = false;
    int fullExactFirst = -1;
    const auto acceptFullExactFirst = [&](int candidate) {
        if (candidate < 0 || candidate + validCount > logicalCount) {
            return false;
        }
        if (!fullExact) {
            fullExact = true;
            fullExactFirst = candidate;
            return true;
        }
        return fullExactFirst == candidate;
    };

    if (reachedOldest && !acceptFullExactFirst(0)) {
        qCWarning(lcTimelineChannel) << "conflicting oldest full navigation context"
                                     << targetPostId;
        return false;
    }
    if (reachedNewest && !acceptFullExactFirst(logicalCount - validCount)) {
        qCWarning(lcTimelineChannel) << "conflicting newest full navigation context"
                                     << targetPostId;
        return false;
    }
    for (int offset = 0; offset < validCount; ++offset) {
        const QString& id = validIds.at(offset);
        const int existing = postIndexes.value(id, -1);
        if (existing < 0 || provisionalPostIds.contains(id)) {
            continue;
        }
        if (!acceptFullExactFirst(existing - offset)) {
            qCWarning(lcTimelineChannel) << "inconsistent full authoritative context overlap"
                                         << targetPostId << id << existing << offset;
            return false;
        }
    }

    // Keep the complete bounded server window if it has exact coordinates.
    // Dropping its edges would make viewport demand fetch those posts again.
    // Limit only provisional islands until an authoritative overlap is known.
    const int selectedFirst = fullExact ? 0 : std::max(0, targetOffset - 15);
    const int selectedLast = fullExact ? validCount - 1 : std::min(validCount - 1, targetOffset + 15);
    const QStringList selected = validIds.mid(selectedFirst,
                                              selectedLast - selectedFirst + 1);
    const bool selectedReachedOldest = reachedOldest && selectedFirst == 0;
    const bool selectedReachedNewest = reachedNewest && selectedLast == validCount - 1;
    const int exactSelectedFirst = fullExact ? fullExactFirst + selectedFirst : -1;
    const bool placed = placeNavigationContext(targetPostId, selected,
                                  selectedReachedOldest, selectedReachedNewest,
                                  exactSelectedFirst);
    // A semantic window replaces the default startup request, even when
    // far from newest. Normal viewport demand still loads either edge.
    if (placed)
        startupTailHandled = true;
    return placed;
}

void ChannelPostSource::requestRange(int first,
                                     int last,
                                     RequestReason reason,
                                     quint64 generation)
{
    Q_UNUSED(generation)
    if (!channelGuard || !repository_.online()) {
        emit rangeRequestFinished(first, last);
        return;
    }

    qCDebug(lcTimelineChannel).nospace()
        << "RANGE_BEGIN source=" << static_cast<const void*>(this)
        << " channel=" << channel.id
        << " requested=[" << first << ',' << last << ']'
        << " count=" << postIds.size()
        << " hasRootCount=" << hasRootCountEstimate
        << " provisional=" << provisionalWindow.isValid();

    if (!hasRootCountEstimate || postIds.isEmpty()) {
        emit rangeRequestFinished(first, last);
        return;
    }
    const int requestedFirst = std::max(0, first);
    const int requestedLast = std::min(static_cast<int>(postIds.size()) - 1, last);
    if (requestedLast < requestedFirst) {
        emit rangeRequestFinished(first, last);
        return;
    }

    // total_msg_count_root is only an initial coordinate estimate. Deleted
    // roots can make it too large, while join/leave and other count-excluded
    // system roots returned by /posts can make it too small. Large top-edge
    // seeks start 3% inside that estimate and repair the oldest boundary in
    // either direction before ordinary page placement resumes.
    if (requestedFirst == 0 && !oldestBoundaryFastPathTried
        && initialBoundaryProbePages() > 1) {
        oldestBoundaryFastPathTried = true;
        QPointer<ChannelPostSource> guard(this);
        probeEstimatedOldestBoundary([guard, first, last] {
            if (guard) {
                emit guard->rangeRequestFinished(first, last);
            }
        });
        return;
    }

    // Select one contiguous unavailable run. If random navigation left an
    // authoritative island inside this viewport demand, the next sync will ask
    // for the other side after this physical request completes.
    int firstMissing = -1;
    int lastMissing = -1;
    for (int index = requestedFirst; index <= requestedLast; ++index) {
        if (isAvailable(index)) {
            if (firstMissing >= 0) {
                break;
            }
            continue;
        }
        if (firstMissing < 0) {
            firstMissing = index;
        }
        lastMissing = index;
    }
    if (firstMissing < 0) {
        emit rangeRequestFinished(first, last);
        return;
    }

    const int missingCount = lastMissing - firstMissing + 1;
    const bool exactPagingAllowed = !provisionalWindow.isValid();

    // Attach only demand that the current exact request is expected to satisfy
    // in full. We deliberately do not extend the gate itself: if the user
    // scrolls farther before the response arrives, that distant demand is
    // free to start independently rather than forming a stale request queue.
    if (exactPagingAllowed && boundaryRequestGate.isActive()
        && reason != RequestReason::Seek
        && boundaryRequestGate.canAttach(firstMissing, lastMissing)) {
        const PostSourceRequestGate::Range expected = boundaryRequestGate.expectedRange();
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_ATTACH requested=[" << first << ',' << last
            << "] expected=[" << expected.first << ',' << expected.last << ']';
        boundaryRequestGate.attach(first, last);
        return;
    }

    QPointer<ChannelPostSource> guard(this);

    // Cursor responses are stronger than the provisional timestamp estimate.
    // If a response proves that more concrete rows fit before/after the
    // provisional island than the current logical spacing allows, first slide
    // the provisional island through adjacent empty slots. If an authoritative
    // neighbour blocks that slide, insert logical slots at the boundary instead
    // of dropping any server-returned identity.
    const auto makeRoomBeforeProvisional = [](ChannelPostSource* source,
                                               int requiredLast) {
        if (!source || !source->provisionalWindow.isValid()) {
            return;
        }
        const ProvisionalWindow window = source->provisionalWindow;
        if (requiredLast < window.first) {
            return;
        }

        const int shift = requiredLast - window.first + 1;
        const int windowCount = static_cast<int>(window.postIds.size());
        bool canSlide = window.last() + shift < source->postIds.size();
        if (canSlide) {
            for (int index = window.last() + 1;
                 index <= window.last() + shift; ++index) {
                if (!source->postIds.at(index).isEmpty()) {
                    canSlide = false;
                    break;
                }
            }
        }

        if (canSlide) {
            const int newFirst = window.first + shift;
            for (int index = window.first; index <= window.last(); ++index) {
                if (source->provisionalPostIds.contains(source->postIds.at(index))) {
                    source->postIds[index].clear();
                }
            }
            for (int offset = 0; offset < windowCount; ++offset) {
                source->postIds[newFirst + offset] = window.postIds.at(offset);
            }
            source->provisionalWindow.first = newFirst;
            source->rebuildIndex();
            source->mappingChanged(window.first, newFirst + windowCount - 1);
            emit source->rangeAvailable(newFirst, newFirst + windowCount - 1);
            qCDebug(lcTimelineChannel).nospace()
                << "RANGE_CURSOR_SHIFT_PROVISIONAL direction=after"
                << " oldFirst=" << window.first
                << " newFirst=" << newFirst
                << " shift=" << shift;
            return;
        }

        source->provisionalWindow.first += shift;
        source->insertEmptyLogicalSlots(window.first, shift);
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_CURSOR_INSERT_GAP direction=after"
            << " first=" << window.first
            << " count=" << shift;
    };

    const auto makeRoomAfterProvisional = [](ChannelPostSource* source,
                                              int requiredFirst) {
        if (!source || !source->provisionalWindow.isValid()) {
            return;
        }
        const ProvisionalWindow window = source->provisionalWindow;
        if (requiredFirst > window.last()) {
            return;
        }

        const int shift = window.last() - requiredFirst + 1;
        const int windowCount = static_cast<int>(window.postIds.size());
        const int newFirst = window.first - shift;
        bool canSlide = newFirst >= 0;
        if (canSlide) {
            for (int index = newFirst; index < window.first; ++index) {
                if (!source->postIds.at(index).isEmpty()) {
                    canSlide = false;
                    break;
                }
            }
        }

        if (canSlide) {
            for (int index = window.first; index <= window.last(); ++index) {
                if (source->provisionalPostIds.contains(source->postIds.at(index))) {
                    source->postIds[index].clear();
                }
            }
            for (int offset = 0; offset < windowCount; ++offset) {
                source->postIds[newFirst + offset] = window.postIds.at(offset);
            }
            source->provisionalWindow.first = newFirst;
            source->rebuildIndex();
            source->mappingChanged(newFirst, window.last());
            emit source->rangeAvailable(newFirst, newFirst + windowCount - 1);
            qCDebug(lcTimelineChannel).nospace()
                << "RANGE_CURSOR_SHIFT_PROVISIONAL direction=before"
                << " oldFirst=" << window.first
                << " newFirst=" << newFirst
                << " shift=" << shift;
            return;
        }

        source->insertEmptyLogicalSlots(window.last() + 1, shift);
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_CURSOR_INSERT_GAP direction=before"
            << " first=" << (window.last() + 1)
            << " count=" << shift;
    };

    // A navigation context whose absolute slot is still provisional must grow
    // from its semantic edge identities. Falling back to an absolute /posts
    // page for the immediately adjacent rows can numerically overlap the
    // provisional slots without sharing any identity. placePage() must defer
    // that collision, and repeating the same page then makes no progress.
    //
    // Extend the provisional island by cursor instead. The target stays at its
    // current estimated logical position; reaching either real channel boundary
    // turns the enlarged context into an exact placement. This path is shared by
    // public channels, DMs and GMs.
    if (provisionalWindow.isValid()) {
        const ProvisionalWindow window = provisionalWindow;
        const int fetchCount = std::max(ServerPageSize, missingCount);

        if (lastMissing == window.first - 1 && !window.postIds.isEmpty()) {
            const QString anchorId = window.postIds.first();
            qCDebug(lcTimelineChannel).nospace()
                << "NAV_CURSOR_EXTEND direction=before requested=["
                << requestedFirst << ',' << requestedLast
                << "] anchorIndex=" << window.first
                << " anchor=" << anchorId
                << " perPage=" << fetchCount;
            repository_.loadChannelBefore(
                channel, anchorId, fetchCount,
                [guard, anchorId, first, last](
                    const PostRepository::Page& result) {
                    if (!guard) {
                        return;
                    }
                    if (result.success && guard->provisionalWindow.isValid()
                        && !guard->provisionalWindow.postIds.isEmpty()
                        && guard->provisionalWindow.postIds.first() == anchorId) {
                        const ProvisionalWindow current = guard->provisionalWindow;
                        QStringList extended = result.postIds;
                        extended.append(current.postIds);
                        const bool reachedOldest = current.reachedOldest
                            || result.prevPostId.isEmpty();
                        if (!result.postIds.isEmpty()
                            || reachedOldest != current.reachedOldest) {
                            int exactFirstHint = -1;
                            if (!result.prevPostId.isEmpty()
                                && guard->isAuthoritativePost(result.prevPostId)) {
                                const int predecessorIndex = guard->indexOfPost(
                                    result.prevPostId);
                                if (predecessorIndex >= 0) {
                                    exactFirstHint = predecessorIndex + 1;
                                    qCDebug(lcTimelineChannel).nospace()
                                        << "NAV_CURSOR_ADJACENCY direction=before"
                                        << " predecessor=" << result.prevPostId
                                        << " contextFirst=" << exactFirstHint;
                                }
                            }
                            guard->placeNavigationContext(
                                current.targetPostId, extended,
                                reachedOldest, current.reachedNewest,
                                exactFirstHint);
                        }
                    }
                    emit guard->rangeRequestFinished(first, last);
                });
            return;
        }

        if (firstMissing == window.last() + 1 && !window.postIds.isEmpty()) {
            const QString anchorId = window.postIds.last();
            qCDebug(lcTimelineChannel).nospace()
                << "NAV_CURSOR_EXTEND direction=after requested=["
                << requestedFirst << ',' << requestedLast
                << "] anchorIndex=" << window.last()
                << " anchor=" << anchorId
                << " perPage=" << fetchCount;
            repository_.loadChannelAfter(
                channel, anchorId, fetchCount,
                [guard, anchorId, first, last](
                    const PostRepository::Page& result) {
                    if (!guard) {
                        return;
                    }
                    if (result.success && guard->provisionalWindow.isValid()
                        && !guard->provisionalWindow.postIds.isEmpty()
                        && guard->provisionalWindow.postIds.last() == anchorId) {
                        const ProvisionalWindow current = guard->provisionalWindow;
                        QStringList extended = current.postIds;
                        extended.append(result.postIds);
                        const bool reachedNewest = current.reachedNewest
                            || result.nextPostId.isEmpty();
                        if (!result.postIds.isEmpty()
                            || reachedNewest != current.reachedNewest) {
                            int exactFirstHint = -1;
                            if (!result.nextPostId.isEmpty()
                                && guard->isAuthoritativePost(result.nextPostId)) {
                                const int successorIndex = guard->indexOfPost(
                                    result.nextPostId);
                                const int extendedCount = static_cast<int>(
                                    extended.size());
                                if (successorIndex >= extendedCount) {
                                    exactFirstHint = successorIndex - extendedCount;
                                    qCDebug(lcTimelineChannel).nospace()
                                        << "NAV_CURSOR_ADJACENCY direction=after"
                                        << " successor=" << result.nextPostId
                                        << " contextFirst=" << exactFirstHint;
                                }
                            }
                            guard->placeNavigationContext(
                                current.targetPostId, extended,
                                current.reachedOldest, reachedNewest,
                                exactFirstHint);
                        }
                    }
                    emit guard->rangeRequestFinished(first, last);
                });
            return;
        }
    }

    // A provisional navigation island must not globally disable semantic cursor
    // walking elsewhere in the channel. Otherwise a wheel scroll that lands in
    // the sparse bridge between an authoritative page and the provisional island
    // falls back to approximate absolute pages forever. Walk from any exact
    // resident neighbour; if that cursor response reaches an identity from the
    // provisional island, the overlap itself proves the island's exact mapping.
    if (firstMissing > 0 && isCursorReadyIndex(firstMissing - 1)) {
        const int anchorIndex = firstMissing - 1;
        const QString anchorId = postIds.at(anchorIndex);
        const int fetchCount = std::max(ServerPageSize, missingCount);
        const bool gated = exactPagingAllowed && reason != RequestReason::Seek
            && !boundaryRequestGate.isActive();
        if (gated) {
            boundaryRequestGate.begin(
                anchorIndex + 1,
                std::min(static_cast<int>(postIds.size()) - 1, anchorIndex + fetchCount),
                first, last);
        }
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_CURSOR direction=after requested=[" << requestedFirst << ','
            << requestedLast << "] anchorIndex=" << anchorIndex
            << " anchor=" << anchorId << " perPage=" << fetchCount
            << " gated=" << gated
            << " provisional=" << provisionalWindow.isValid();
        repository_.loadChannelAfter(
            channel, anchorId, fetchCount,
            [guard, anchorId, first, last, gated, makeRoomBeforeProvisional](
                const PostRepository::Page& result) {
                if (!guard) {
                    return;
                }
                if (result.success && !result.postIds.isEmpty()) {
                    int currentAnchorIndex = guard->indexOfPost(anchorId);
                    bool safeToPublish = currentAnchorIndex >= 0;
                    bool reconciledProvisional = false;

                    if (safeToPublish && guard->provisionalWindow.isValid()) {
                        const ProvisionalWindow window = guard->provisionalWindow;
                        const auto exactMatch = ChannelGapReconciliation::matchAfter(
                            currentAnchorIndex, result.postIds,
                            result.nextPostId, window.postIds);
                        const int exactContextFirst = exactMatch.first;
                        if (exactMatch.conflict) {
                            qCWarning(lcTimelineChannel).nospace()
                                << "RANGE_CURSOR_RECONCILE direction=after"
                                << " reason=inconsistent-overlap"
                                << " anchorIndex=" << currentAnchorIndex;
                            safeToPublish = false;
                        } else if (exactMatch.isExact()
                                   && !window.postIds.isEmpty()
                                   && result.nextPostId == window.postIds.first()) {
                            qCDebug(lcTimelineChannel).nospace()
                                << "RANGE_CURSOR_ADJACENCY direction=after"
                                << " next=" << result.nextPostId
                                << " contextFirst=" << exactContextFirst;
                        }
                        if (safeToPublish && exactContextFirst >= 0) {
                            qCDebug(lcTimelineChannel).nospace()
                                << "RANGE_CURSOR_RECONCILE direction=after"
                                << " anchorIndex=" << currentAnchorIndex
                                << " contextFirst=" << exactContextFirst
                                << " target=" << window.targetPostId;
                            safeToPublish = guard->placeNavigationContext(
                                window.targetPostId, window.postIds,
                                window.reachedOldest, window.reachedNewest,
                                exactContextFirst);
                            reconciledProvisional = safeToPublish;
                        }

                        if (safeToPublish && !reconciledProvisional
                            && guard->provisionalWindow.isValid()
                            && currentAnchorIndex < guard->provisionalWindow.first) {
                            const int pageLast = currentAnchorIndex
                                + static_cast<int>(result.postIds.size());
                            switch (ChannelGapReconciliation::gapAfter(
                                        pageLast, guard->provisionalWindow.first,
                                        result.nextPostId)) {
                            case ChannelGapReconciliation::GapDecision::ReserveOne:
                                makeRoomBeforeProvisional(guard, pageLast + 1);
                                break;
                            case ChannelGapReconciliation::GapDecision::Reject:
                                qCWarning(lcTimelineChannel).nospace()
                                    << "RANGE_CURSOR_RECONCILE direction=after"
                                    << " reason=newest-before-provisional"
                                    << " pageLast=" << pageLast
                                    << " provisionalFirst="
                                    << guard->provisionalWindow.first;
                                safeToPublish = false;
                                break;
                            case ChannelGapReconciliation::GapDecision::None:
                                break;
                            }
                        }
                    }

                    if (safeToPublish) {
                        currentAnchorIndex = guard->indexOfPost(anchorId);
                        if (currentAnchorIndex >= 0) {
                            const int requiredCount = currentAnchorIndex + 1
                                + static_cast<int>(result.postIds.size());
                            if (requiredCount > guard->postIds.size()) {
                                guard->resizeLogicalTail(requiredCount);
                            }
                            guard->publishExactWindow(guard->assignExactWindow(
                                currentAnchorIndex + 1, result.postIds));
                        }
                    }
                }
                if (gated) {
                    guard->finishBoundaryRequest();
                } else {
                    emit guard->rangeRequestFinished(first, last);
                }
            });
        return;
    }

    if (lastMissing + 1 < static_cast<int>(postIds.size())
        && isCursorReadyIndex(lastMissing + 1)) {
        const int anchorIndex = lastMissing + 1;
        const QString anchorId = postIds.at(anchorIndex);
        const int fetchCount = std::max(ServerPageSize, missingCount);
        const bool gated = exactPagingAllowed && reason != RequestReason::Seek
            && !boundaryRequestGate.isActive();
        if (gated) {
            boundaryRequestGate.begin(
                std::max(0, anchorIndex - fetchCount),
                anchorIndex - 1,
                first, last);
        }
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_CURSOR direction=before requested=[" << requestedFirst << ','
            << requestedLast << "] anchorIndex=" << anchorIndex
            << " anchor=" << anchorId << " perPage=" << fetchCount
            << " gated=" << gated
            << " provisional=" << provisionalWindow.isValid();
        repository_.loadChannelBefore(
            channel, anchorId, fetchCount,
            [guard, anchorId, first, last, gated, makeRoomAfterProvisional](
                const PostRepository::Page& result) {
                if (!guard) {
                    return;
                }
                if (result.success && !result.postIds.isEmpty()) {
                    int currentAnchorIndex = guard->indexOfPost(anchorId);
                    bool safeToPublish = currentAnchorIndex >= 0;
                    const int count = static_cast<int>(result.postIds.size());

                    // A predecessor cursor proves at least one more raw row
                    // exists. Keep that unresolved position demandable even if
                    // filtering removes every post in this response.
                    const int requiredPrefix = count + (result.prevPostId.isEmpty() ? 0 : 1);
                    if (safeToPublish && requiredPrefix > currentAnchorIndex) {
                        guard->insertLogicalPrefix(requiredPrefix - currentAnchorIndex);
                        currentAnchorIndex = guard->indexOfPost(anchorId);
                    }

                    int pageFirst = currentAnchorIndex - count;
                    bool reconciledProvisional = false;

                    if (safeToPublish && guard->provisionalWindow.isValid()) {
                        const ProvisionalWindow window = guard->provisionalWindow;
                        const auto exactMatch = ChannelGapReconciliation::matchBefore(
                            pageFirst, result.postIds,
                            result.prevPostId, window.postIds);
                        const int exactContextFirst = exactMatch.first;
                        if (exactMatch.conflict) {
                            qCWarning(lcTimelineChannel).nospace()
                                << "RANGE_CURSOR_RECONCILE direction=before"
                                << " reason=inconsistent-overlap"
                                << " anchorIndex=" << currentAnchorIndex;
                            safeToPublish = false;
                        } else if (exactMatch.isExact()
                                   && !window.postIds.isEmpty()
                                   && result.prevPostId == window.postIds.last()) {
                            qCDebug(lcTimelineChannel).nospace()
                                << "RANGE_CURSOR_ADJACENCY direction=before"
                                << " prev=" << result.prevPostId
                                << " contextFirst=" << exactContextFirst;
                        }
                        if (safeToPublish && exactContextFirst >= 0) {
                            qCDebug(lcTimelineChannel).nospace()
                                << "RANGE_CURSOR_RECONCILE direction=before"
                                << " anchorIndex=" << currentAnchorIndex
                                << " contextFirst=" << exactContextFirst
                                << " target=" << window.targetPostId;
                            safeToPublish = guard->placeNavigationContext(
                                window.targetPostId, window.postIds,
                                window.reachedOldest, window.reachedNewest,
                                exactContextFirst);
                            reconciledProvisional = safeToPublish;
                        }

                        if (safeToPublish && !reconciledProvisional
                            && guard->provisionalWindow.isValid()
                            && currentAnchorIndex > guard->provisionalWindow.last()) {
                            switch (ChannelGapReconciliation::gapBefore(
                                        pageFirst, guard->provisionalWindow.last(),
                                        result.prevPostId)) {
                            case ChannelGapReconciliation::GapDecision::ReserveOne:
                                makeRoomAfterProvisional(guard, pageFirst - 1);
                                currentAnchorIndex = guard->indexOfPost(anchorId);
                                pageFirst = currentAnchorIndex - count;
                                break;
                            case ChannelGapReconciliation::GapDecision::Reject:
                                qCWarning(lcTimelineChannel).nospace()
                                    << "RANGE_CURSOR_RECONCILE direction=before"
                                    << " reason=oldest-after-provisional"
                                    << " pageFirst=" << pageFirst
                                    << " provisionalLast="
                                    << guard->provisionalWindow.last();
                                safeToPublish = false;
                                break;
                            case ChannelGapReconciliation::GapDecision::None:
                                break;
                            }
                        }
                    }

                    if (safeToPublish && pageFirst >= 0) {
                        guard->publishExactWindow(guard->assignExactWindow(
                            pageFirst, result.postIds));
                    }
                }
                if (gated) {
                    guard->finishBoundaryRequest();
                } else {
                    emit guard->rangeRequestFinished(first, last);
                }
            });
        return;
    }

    // The newest channel edge is authoritative and page zero is the cheapest
    // bootstrap. Size it to the contiguous viewport demand instead of issuing
    // several ten-post page requests just because LongList wants two screens of
    // prefetched rows.
    if (requestedLast == static_cast<int>(postIds.size()) - 1) {
        const int fetchCount = std::max(
            ServerPageSize, static_cast<int>(postIds.size()) - firstMissing);
        const int expectedFirst = std::max(
            0, static_cast<int>(postIds.size()) - fetchCount);
        const bool gated = exactPagingAllowed && reason != RequestReason::Seek
            && !boundaryRequestGate.isActive();
        if (gated) {
            boundaryRequestGate.begin(expectedFirst,
                                      static_cast<int>(postIds.size()) - 1,
                                      first, last);
        }
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_TAIL requested=[" << requestedFirst << ',' << requestedLast
            << "] perPage=" << fetchCount << " expectedFirst=" << expectedFirst
            << " gated=" << gated;
        ++tailPageRequests;
        repository_.loadChannelPage(
            channel, 0, fetchCount,
            [guard, first, last, gated](const PostRepository::Page& result) {
                if (!guard) {
                    return;
                }
                --guard->tailPageRequests;
                if (result.success) {
                    guard->startupTailHandled = true;
                    if (result.postIds.empty()) {
                        guard->reconcileRootCount(0);
                    } else {
                        guard->placePage(0, result.postIds, result.prevPostId);
                    }
                }
                if (gated) {
                    guard->finishBoundaryRequest();
                } else {
                    emit guard->rangeRequestFinished(first, last);
                }
                if (guard && guard->startupValidationDeferred && !guard->tailPageRequests) {
                    guard->startupValidationDeferred = false;
                    guard->validateStartupTail();
                }
            });
        return;
    }

    // Disconnected/random positions and provisional navigation reconciliation
    // still use absolute pages. They are intentionally independent from an
    // unrelated in-flight exact scroll request.
    const int newestPage = pageForIndex(lastMissing);
    const int oldestPage = pageForIndex(firstMissing);
    const int pageCount = oldestPage - newestPage + 1;
    if (pageCount <= 0) {
        emit rangeRequestFinished(first, last);
        return;
    }

    auto pending = std::make_shared<int>(pageCount);
    const auto finishPage = [guard, pending, first, last] {
        if (!guard) {
            return;
        }
        if (--(*pending) == 0) {
            emit guard->rangeRequestFinished(first, last);
        }
    };

    for (int page = newestPage; page <= oldestPage; ++page) {
        qCDebug(lcTimelineChannel).nospace()
            << "RANGE_PAGE requested=[" << requestedFirst << ',' << requestedLast
            << "] missing=[" << firstMissing << ',' << lastMissing
            << "] page=" << page << " perPage=" << ServerPageSize;
        repository_.loadChannelPage(
            channel, page, ServerPageSize,
            [guard, page, requestedFirst, oldestPage, finishPage](
                const PostRepository::Page& result) {
                if (!guard) {
                    return;
                }
                if (!result.success) {
                    finishPage();
                    return;
                }
                if (result.postIds.isEmpty()) {
                    guard->resolveOldestBoundary(page, finishPage);
                    return;
                }

                guard->placePage(page, result.postIds, result.prevPostId);

                // For small estimates we deliberately take the normal ten-post
                // path first. If the estimated oldest page is full, however,
                // the count may be an underestimate (for example because
                // join/leave system posts are excluded from the counter). Keep
                // this request open and search farther into older pages.
                if (requestedFirst == 0 && page == oldestPage
                    && result.postIds.size() == ServerPageSize
                    && !guard->oldestBoundaryFastPathTried) {
                    guard->resolveOldestBoundaryFromNonEmpty(page, finishPage);
                    return;
                }
                finishPage();
            });
    }
}

void ChannelPostSource::probeEstimatedOldestBoundary(
    std::function<void()> completion)
{
    if (completion) {
        oldestBoundaryWaiters.push_back(std::move(completion));
    }
    if (oldestBoundaryProbeInFlight || postIds.isEmpty()) {
        return;
    }

    oldestBoundaryProbeInFlight = true;
    oldestBoundaryNonEmptyPage = -1;
    oldestBoundaryEmptyPage = -1;
    oldestBoundaryProbeStep = initialBoundaryProbePages();
    oldestBoundarySearchLimitPage = pageForIndex(0);
    oldestBoundaryMaterializedFullPage = -1;

    // Start at the expected deletion distance instead of spending a round trip
    // on the estimated oldest page. Empty means the estimate was too large and
    // we step inward. Existing data is searched outward to the estimate; if the
    // estimated page is full, search continues beyond it because count-excluded
    // system roots can make total_msg_count_root an underestimate as well.
    const int page = std::max(0,
                              oldestBoundarySearchLimitPage - oldestBoundaryProbeStep);
    const int offset = page * ServerPageSize;
    qCDebug(lcTimelineChannel).nospace()
        << "OLDEST_BOUNDARY_INITIAL page=" << page
        << " offset=" << offset
        << " limit=" << oldestBoundarySearchLimitPage
        << " step=" << oldestBoundaryProbeStep
        << " perPage=1";

    QPointer<ChannelPostSource> guard(this);
    repository_.loadChannelPage(
        channel, offset, 1,
        [guard, page, offset](const PostRepository::Page& result) {
            if (!guard || !guard->oldestBoundaryProbeInFlight) {
                return;
            }
            if (!result.success) {
                guard->finishOldestBoundaryProbe();
                return;
            }

            const bool exists = !result.postIds.isEmpty();
            qCDebug(lcTimelineChannel).nospace()
                << "OLDEST_BOUNDARY_INITIAL_RESULT page=" << page
                << " offset=" << offset
                << " exists=" << exists;

            if (exists) {
                guard->oldestBoundaryNonEmptyPage = page;
            } else {
                guard->oldestBoundaryEmptyPage = page;
            }
            guard->probeOldestBoundary();
        });
}

void ChannelPostSource::resolveOldestBoundary(int emptyPage,
                                              std::function<void()> completion)
{
    if (completion) {
        oldestBoundaryWaiters.push_back(std::move(completion));
    }

    oldestBoundaryFastPathTried = true;
    emptyPage = std::max(0, emptyPage);
    if (oldestBoundaryProbeInFlight) {
        if (oldestBoundaryEmptyPage < 0 || emptyPage < oldestBoundaryEmptyPage) {
            oldestBoundaryEmptyPage = emptyPage;
        }
        return;
    }

    oldestBoundaryProbeInFlight = true;
    oldestBoundaryNonEmptyPage = -1;
    oldestBoundaryEmptyPage = emptyPage;
    oldestBoundaryProbeStep = initialBoundaryProbePages();
    oldestBoundarySearchLimitPage = -1;
    oldestBoundaryMaterializedFullPage = -1;
    probeOldestBoundary();
}

void ChannelPostSource::resolveOldestBoundaryFromNonEmpty(
    int nonEmptyPage, std::function<void()> completion)
{
    if (completion) {
        oldestBoundaryWaiters.push_back(std::move(completion));
    }

    oldestBoundaryFastPathTried = true;
    nonEmptyPage = std::max(0, nonEmptyPage);
    if (oldestBoundaryProbeInFlight) {
        if (oldestBoundaryEmptyPage < 0 || nonEmptyPage < oldestBoundaryEmptyPage) {
            oldestBoundaryNonEmptyPage = std::max(oldestBoundaryNonEmptyPage,
                                                  nonEmptyPage);
            oldestBoundaryMaterializedFullPage = std::max(
                oldestBoundaryMaterializedFullPage, nonEmptyPage);
        }
        return;
    }

    oldestBoundaryProbeInFlight = true;
    oldestBoundaryNonEmptyPage = nonEmptyPage;
    oldestBoundaryEmptyPage = -1;
    // First check the adjacent page. Exact multiples of ten are common, so one
    // cheap probe should prove them before exponential outward stepping begins.
    oldestBoundaryProbeStep = 1;
    oldestBoundarySearchLimitPage = -1;
    oldestBoundaryMaterializedFullPage = nonEmptyPage;
    probeOldestBoundary();
}

void ChannelPostSource::probeOldestBoundary()
{
    if (!oldestBoundaryProbeInFlight) {
        return;
    }

    if (oldestBoundaryEmptyPage == 0) {
        reconcileRootCount(0);
        finishOldestBoundaryProbe();
        return;
    }

    // A full materialized page followed immediately by known emptiness proves
    // an exact multiple-of-ten boundary without re-fetching that page.
    if (oldestBoundaryNonEmptyPage >= 0
        && oldestBoundaryEmptyPage == oldestBoundaryNonEmptyPage + 1
        && oldestBoundaryMaterializedFullPage == oldestBoundaryNonEmptyPage) {
        reconcileRootCount(oldestBoundaryEmptyPage * ServerPageSize);
        finishOldestBoundaryProbe();
        return;
    }

    // If the 3% heuristic is only one page, materializing the candidate block
    // is cheaper than maintaining a separate probe phase. Once binary search
    // leaves at most two unknown pages, stop spending one-root probes on them:
    // materialize the first unknown ten-post page instead. A short/empty page
    // resolves the boundary immediately; a full page needs at most one adjacent
    // ten-post page and both payloads are useful to the viewport/prefetch window.
    if ((oldestBoundaryNonEmptyPage < 0 && oldestBoundaryProbeStep == 1)
        || (oldestBoundaryNonEmptyPage >= 0 && oldestBoundaryEmptyPage >= 0
            && oldestBoundaryEmptyPage - oldestBoundaryNonEmptyPage <= 3)) {
        if (oldestBoundaryNonEmptyPage < 0) {
            oldestBoundaryProbeStep = 2;
            loadOldestBoundaryPage(std::max(0, oldestBoundaryEmptyPage - 1));
        } else if (oldestBoundaryEmptyPage == oldestBoundaryNonEmptyPage + 1) {
            loadOldestBoundaryPage(oldestBoundaryNonEmptyPage);
        } else {
            loadOldestBoundaryPage(oldestBoundaryNonEmptyPage + 1);
        }
        return;
    }

    int page = -1;
    if (oldestBoundaryNonEmptyPage >= 0 && oldestBoundaryEmptyPage < 0) {
        if (oldestBoundarySearchLimitPage >= 0) {
            // The initial 3% probe found data. Walk outward toward the reported
            // boundary without assuming it is empty.
            if (oldestBoundaryNonEmptyPage >= oldestBoundarySearchLimitPage) {
                loadOldestBoundaryPage(oldestBoundaryNonEmptyPage);
                return;
            }
            page = oldestBoundaryNonEmptyPage
                + (oldestBoundarySearchLimitPage - oldestBoundaryNonEmptyPage + 1) / 2;
        } else {
            // A full reported-boundary page proves that the count may be too
            // small. Probe one adjacent page first, then grow the outward step
            // exponentially. Existence is monotonic in absolute page space.
            const int step = std::max(1, oldestBoundaryProbeStep);
            const qint64 candidate = static_cast<qint64>(oldestBoundaryNonEmptyPage)
                + step;
            if (candidate > std::numeric_limits<int>::max()) {
                finishOldestBoundaryProbe();
                return;
            }
            page = static_cast<int>(candidate);
            if (step == 1) {
                oldestBoundaryProbeStep = std::max(2, initialBoundaryProbePages());
            } else {
                oldestBoundaryProbeStep = std::min(
                    std::numeric_limits<int>::max() / 2, step * 2);
            }
        }
    } else if (oldestBoundaryNonEmptyPage < 0) {
        page = std::max(0, oldestBoundaryEmptyPage - oldestBoundaryProbeStep);
        oldestBoundaryProbeStep = std::min(oldestBoundaryEmptyPage + 1,
                                           oldestBoundaryProbeStep * 2);
    } else {
        page = oldestBoundaryNonEmptyPage
            + (oldestBoundaryEmptyPage - oldestBoundaryNonEmptyPage) / 2;
    }

    const int offset = page * ServerPageSize;
    qCDebug(lcTimelineChannel).nospace()
        << "OLDEST_BOUNDARY_PROBE page=" << page
        << " offset=" << offset
        << " nonEmpty=" << oldestBoundaryNonEmptyPage
        << " empty=" << oldestBoundaryEmptyPage
        << " step=" << oldestBoundaryProbeStep
        << " perPage=1";

    QPointer<ChannelPostSource> guard(this);
    repository_.loadChannelPage(
        channel, offset, 1,
        [guard, page, offset](const PostRepository::Page& result) {
            if (!guard || !guard->oldestBoundaryProbeInFlight) {
                return;
            }
            if (!result.success) {
                guard->finishOldestBoundaryProbe();
                return;
            }

            const bool exists = !result.postIds.isEmpty();
            qCDebug(lcTimelineChannel).nospace()
                << "OLDEST_BOUNDARY_INITIAL_RESULT page=" << page
                << " offset=" << offset
                << " exists=" << exists;

            if (exists) {
                guard->oldestBoundaryNonEmptyPage = std::max(
                    guard->oldestBoundaryNonEmptyPage, page);
            } else if (guard->oldestBoundaryEmptyPage < 0) {
                guard->oldestBoundaryEmptyPage = page;
            } else {
                guard->oldestBoundaryEmptyPage = std::min(
                    guard->oldestBoundaryEmptyPage, page);
            }
            guard->probeOldestBoundary();
        });
}

void ChannelPostSource::loadOldestBoundaryPage(int page)
{
    if (!oldestBoundaryProbeInFlight) {
        return;
    }

    page = std::max(0, page);
    qCDebug(lcTimelineChannel).nospace()
        << "OLDEST_BOUNDARY_PAGE page=" << page
        << " perPage=" << ServerPageSize;

    QPointer<ChannelPostSource> guard(this);
    repository_.loadChannelPage(
        channel, page, ServerPageSize,
        [guard, page](const PostRepository::Page& result) {
            if (!guard || !guard->oldestBoundaryProbeInFlight) {
                return;
            }
            if (!result.success) {
                guard->finishOldestBoundaryProbe();
                return;
            }

            qCDebug(lcTimelineChannel).nospace()
                << "OLDEST_BOUNDARY_PAGE_RESULT page=" << page
                << " returned=" << result.postIds.size();

            if (result.postIds.isEmpty()) {
                if (guard->oldestBoundaryEmptyPage < 0) {
                    guard->oldestBoundaryEmptyPage = page;
                } else {
                    guard->oldestBoundaryEmptyPage = std::min(
                        guard->oldestBoundaryEmptyPage, page);
                }
                if (guard->oldestBoundaryNonEmptyPage >= page) {
                    guard->oldestBoundaryNonEmptyPage = -1;
                    guard->oldestBoundaryMaterializedFullPage = -1;
                }
                if (guard->oldestBoundaryNonEmptyPage >= 0
                    && guard->oldestBoundaryEmptyPage
                        == guard->oldestBoundaryNonEmptyPage + 1) {
                    if (guard->oldestBoundaryMaterializedFullPage
                        == guard->oldestBoundaryNonEmptyPage) {
                        guard->reconcileRootCount(
                            guard->oldestBoundaryEmptyPage * ServerPageSize);
                        guard->finishOldestBoundaryProbe();
                    } else {
                        guard->loadOldestBoundaryPage(
                            guard->oldestBoundaryNonEmptyPage);
                    }
                    return;
                }
                guard->probeOldestBoundary();
                return;
            }

            guard->oldestBoundaryNonEmptyPage = std::max(
                guard->oldestBoundaryNonEmptyPage, page);
            const int returned = static_cast<int>(result.postIds.size());
            if (returned < ServerPageSize) {
                guard->placePage(page, result.postIds, result.prevPostId);
                guard->finishOldestBoundaryProbe();
                return;
            }

            guard->placePage(page, result.postIds, result.prevPostId);
            guard->oldestBoundaryMaterializedFullPage = page;
            if (guard->oldestBoundaryEmptyPage == page + 1) {
                guard->reconcileRootCount((page + 1) * ServerPageSize);
                guard->finishOldestBoundaryProbe();
                return;
            }
            if (guard->oldestBoundaryEmptyPage == page + 2) {
                guard->loadOldestBoundaryPage(page + 1);
                return;
            }

            // Reaching a full reported oldest page is not a boundary proof:
            // total_msg_count_root excludes join/leave and some other visible
            // system roots. Switch from the estimated limit to outward
            // exponential probing until /posts itself proves the edge.
            if (guard->oldestBoundaryEmptyPage < 0) {
                if (guard->oldestBoundarySearchLimitPage >= 0
                    && page >= guard->oldestBoundarySearchLimitPage) {
                    guard->oldestBoundarySearchLimitPage = -1;
                    guard->oldestBoundaryProbeStep = 1;
                }
                guard->probeOldestBoundary();
                return;
            }
            guard->probeOldestBoundary();
        });
}

void ChannelPostSource::finishOldestBoundaryProbe()
{
    auto waiters = std::move(oldestBoundaryWaiters);
    oldestBoundaryWaiters.clear();
    oldestBoundaryProbeInFlight = false;
    oldestBoundaryNonEmptyPage = -1;
    oldestBoundaryEmptyPage = -1;
    oldestBoundaryProbeStep = 1;
    oldestBoundarySearchLimitPage = -1;
    oldestBoundaryMaterializedFullPage = -1;

    for (auto& waiter : waiters) {
        if (waiter) {
            waiter();
        }
    }
}

void ChannelPostSource::finishBoundaryRequest()
{
    const QVector<PostSourceRequestGate::Range> waiters = boundaryRequestGate.finish();
    for (const PostSourceRequestGate::Range& waiter : waiters) {
        emit rangeRequestFinished(waiter.first, waiter.last);
    }
}

void ChannelPostSource::reconcileRootCount(int actualCount)
{
    actualCount = std::max(0, actualCount);
    const int oldCount = static_cast<int>(postIds.size());

    // Preserve the discovered difference from Mattermost's message counter so
    // later metadata refreshes do not recreate a deleted-root phantom prefix or
    // discard count-excluded system roots. The server counter can subsequently
    // advance with normal messages; this signed adjustment advances with it.
    rootCountAdjustment = actualCount - std::max(0, channel.total_msg_count_root);

    if (actualCount == oldCount) {
        return;
    }

    if (actualCount > oldCount) {
        const int addPrefix = actualCount - oldCount;
        qCDebug(lcTimelineChannel).nospace()
            << "OLDEST_COUNT_RECONCILE addPrefix=" << addPrefix
            << " oldCount=" << oldCount
            << " actualCount=" << actualCount;
        insertLogicalPrefix(addPrefix);
        return;
    }

    const int removePrefix = oldCount - actualCount;
    qCDebug(lcTimelineChannel).nospace()
        << "OLDEST_COUNT_RECONCILE removePrefix=" << removePrefix
        << " oldCount=" << oldCount
        << " actualCount=" << actualCount;
    removeLogicalRange(0, removePrefix);
}

void ChannelPostSource::ensureMinimumRootCount(int minimumCount)
{
    minimumCount = std::max(0, minimumCount);
    const int oldCount = static_cast<int>(postIds.size());
    if (minimumCount <= oldCount) {
        return;
    }

    const int addPrefix = minimumCount - oldCount;
    qCDebug(lcTimelineChannel).nospace()
        << "OLDEST_COUNT_EXPAND addPrefix=" << addPrefix
        << " oldCount=" << oldCount
        << " minimumCount=" << minimumCount;
    insertLogicalPrefix(addPrefix);
}

void ChannelPostSource::insertLogicalPrefix(int count)
{
    count = std::max(0, count);
    if (count == 0) {
        return;
    }

    boundaryRequestGate.invalidateCoverage();
    if (provisionalWindow.isValid()) {
        provisionalWindow.first += count;
    }
    insertEmptyLogicalSlots(0, count);
}

bool ChannelPostSource::canRequestBeforeFirst() const
{
    return !hasRootCountEstimate && moreBeforeFirst;
}

void ChannelPostSource::requestBeforeFirst(RequestReason reason, quint64 generation)
{
    Q_UNUSED(reason)
    Q_UNUSED(generation)
    requestEarlier(ServerPageSize);
}

void ChannelPostSource::requestEarlier(int rows)
{

    if (!channelGuard || !repository_.online() || hasRootCountEstimate || !moreBeforeFirst || beforeRequestInFlight) {
        return;
    }

    beforeRequestInFlight = true;
    QPointer<ChannelPostSource> guard(this);
    auto completed = [guard](const PostRepository::Page& result) {
        if (!guard) {
            return;
        }
        guard->beforeRequestInFlight = false;
        if (!result.success) {
            emit guard->beforeFirstRequestFinished();
            return;
        }

        QStringList discovered;
        discovered.reserve(result.postIds.size());
        for (const QString& id : result.postIds) {
            if (!id.isEmpty() && guard->indexOfPost(id) < 0) {
                discovered.push_back(id);
            }
        }

        if (!discovered.isEmpty()) {
            guard->prependDiscovered(discovered);
        }

        // An empty cursor or an empty non-overlapping result is a real boundary
        // for this compatibility walk. Keeping the flag set in that state would
        // cause every top-edge gesture to repeat the same request forever.
        guard->moreBeforeFirst = !result.prevPostId.isEmpty() && !discovered.isEmpty();
        emit guard->beforeFirstRequestFinished();
    };

    if (postIds.isEmpty()) {
        repository_.loadChannelPage(
            channel, 0, ServerPageSize, std::move(completed));
        return;
    }

    repository_.loadChannelBefore(
        channel, postIds.first(), std::clamp(rows, ServerPageSize, 100), std::move(completed));
}

int ChannelPostSource::currentLogicalCount() const
{
    if (hasRootCountEstimate) {
        const int adjustedServerCount = std::max(
            0, channel.total_msg_count_root + rootCountAdjustment);
        return std::max(static_cast<int>(postIds.size()), adjustedServerCount);
    }
    return static_cast<int>(postIds.size());
}

int ChannelPostSource::pageForIndex(int index) const
{
    if (postIds.isEmpty()) {
        return 0;
    }
    index = std::max(0, std::min(index, static_cast<int>(postIds.size()) - 1));
    return (static_cast<int>(postIds.size()) - 1 - index) / ServerPageSize;
}

int ChannelPostSource::initialBoundaryProbePages() const
{
    const qint64 numerator = static_cast<qint64>(postIds.size())
        * InitialBoundaryProbePercent;
    const qint64 denominator = 100LL * ServerPageSize;
    return std::max(1, static_cast<int>((numerator + denominator - 1) / denominator));
}

int ChannelPostSource::estimateIndexForPost(const BackendPost& post) const
{
    const int count = static_cast<int>(postIds.size());
    if (count <= 1) {
        return 0;
    }

    int lowerIndex = -1;
    int upperIndex = -1;
    uint64_t lowerTime = 0;
    uint64_t upperTime = std::numeric_limits<uint64_t>::max();

    for (int index = 0; index < count; ++index) {
        const QString& id = postIds.at(index);
        if (id.isEmpty() || !isAuthoritativePost(id) || id == post.id) {
            continue;
        }
        BackendPost* current = channel.postIdToPost.value(id, nullptr);
        if (!current) {
            continue;
        }
        if (current->create_at <= post.create_at && current->create_at >= lowerTime) {
            lowerTime = current->create_at;
            lowerIndex = index;
        }
        if (current->create_at >= post.create_at && current->create_at <= upperTime) {
            upperTime = current->create_at;
            upperIndex = index;
        }
    }

    const auto interpolate = [](int firstIndex, uint64_t firstTime,
                                int lastIndex, uint64_t lastTime,
                                uint64_t targetTime) {
        if (lastIndex <= firstIndex || lastTime <= firstTime) {
            return firstIndex;
        }
        const long double fraction = std::max<long double>(0.0L,
            std::min<long double>(1.0L,
                static_cast<long double>(targetTime - firstTime)
                    / static_cast<long double>(lastTime - firstTime)));
        return firstIndex + static_cast<int>(std::llround(
            fraction * static_cast<long double>(lastIndex - firstIndex)));
    };

    if (lowerIndex >= 0 && upperIndex >= 0) {
        if (lowerTime == upperTime) {
            return (lowerIndex + upperIndex) / 2;
        }
        if (upperIndex > lowerIndex && upperTime > lowerTime) {
            return interpolate(lowerIndex, lowerTime, upperIndex, upperTime, post.create_at);
        }
    }

    // One-sided authoritative knowledge only gives an inequality, not
    // adjacency. Use the corresponding channel time boundary as the other
    // interpolation anchor instead of the old and badly wrong index +/- 1.
    if (lowerIndex >= 0) {
        const uint64_t newestTime = std::max(channel.last_post_at, lowerTime);
        if (lowerIndex < count - 1 && newestTime > lowerTime
            && post.create_at >= lowerTime) {
            return interpolate(lowerIndex, lowerTime, count - 1, newestTime, post.create_at);
        }
        return lowerIndex;
    }
    if (upperIndex >= 0) {
        const uint64_t oldestTime = std::min(channel.create_at, upperTime);
        if (upperIndex > 0 && upperTime > oldestTime
            && post.create_at <= upperTime && post.create_at >= oldestTime) {
            return interpolate(0, oldestTime, upperIndex, upperTime, post.create_at);
        }
        return upperIndex;
    }

    const uint64_t oldest = channel.create_at;
    const uint64_t newest = std::max(channel.last_post_at, oldest);
    if (newest > oldest && post.create_at >= oldest) {
        return interpolate(0, oldest, count - 1, newest,
                           std::min(post.create_at, newest));
    }
    return count / 2;
}

int ChannelPostSource::findFreeWindowFirst(const QVector<QString>& ids,
                                           int windowSize,
                                           int preferredFirst) const
{
    const int count = static_cast<int>(ids.size());
    if (windowSize <= 0 || windowSize > count) {
        return -1;
    }

    const int maxFirst = count - windowSize;
    preferredFirst = std::max(0, std::min(preferredFirst, maxFirst));

    const auto isFree = [&ids, windowSize](int first) {
        for (int offset = 0; offset < windowSize; ++offset) {
            if (!ids.at(first + offset).isEmpty()) {
                return false;
            }
        }
        return true;
    };

    if (isFree(preferredFirst)) {
        return preferredFirst;
    }
    for (int distance = 1; distance <= maxFirst; ++distance) {
        const int before = preferredFirst - distance;
        if (before >= 0 && isFree(before)) {
            return before;
        }
        const int after = preferredFirst + distance;
        if (after <= maxFirst && isFree(after)) {
            return after;
        }
    }
    return -1;
}

bool ChannelPostSource::isAuthoritativePost(const QString& postId) const
{
    return !postId.isEmpty() && postIndexes.contains(postId)
        && !provisionalPostIds.contains(postId);
}

bool ChannelPostSource::isCursorReadyIndex(int index) const
{
    if (index < 0 || index >= static_cast<int>(postIds.size())) {
        return false;
    }
    return isAuthoritativePost(postIds.at(index)) && isAvailable(index);
}

bool ChannelPostSource::placeNavigationContext(const QString& targetPostId,
                                               const QStringList& chronologicalIds,
                                               bool reachedOldest,
                                               bool reachedNewest,
                                               int exactFirstHint)
{
    const QStringList ids = uniqueChronological(chronologicalIds);
    const int targetOffset = ids.indexOf(targetPostId);
    const int contextCount = static_cast<int>(ids.size());
    if (targetOffset < 0 || contextCount <= 0) {
        return false;
    }

    BackendPost* target = channel.postIdToPost.value(targetPostId, nullptr);
    if (!target || target->hidden || !target->root_id.isEmpty()) {
        return false;
    }

    // The root message counter is not an absolute /posts row count: system
    // roots may be omitted. A cursor extension can overlap a known exact post
    // at a lower logical index than its offset in the server context. That
    // negative inferred first is proof of a missing *prefix*, not a corrupt
    // server overlap. Insert only the proven deficit before accepting the
    // context; do not shift unrelated exact identities independently.
    bool hasExactOverlap = false;
    bool conflictingExactOverlap = false;
    int inferredFirst = 0;
    for (int offset = 0; offset < contextCount; ++offset) {
        const QString& id = ids.at(offset);
        const int existing = postIndexes.value(id, -1);
        if (existing < 0 || provisionalPostIds.contains(id)) {
            continue;
        }
        const int candidate = existing - offset;
        if (hasExactOverlap && inferredFirst != candidate) {
            conflictingExactOverlap = true;
            break;
        }
        hasExactOverlap = true;
        inferredFirst = candidate;
    }
    if (hasExactOverlap && !conflictingExactOverlap && inferredFirst < 0) {
        const int missingPrefix = -inferredFirst;
        qCDebug(lcTimelineChannel).nospace()
            << "NAV_CONTEXT_CORRECT_PREFIX channel=" << channel.id
            << " target=" << targetPostId
            << " insert=" << missingPrefix
            << " inferredFirst=" << inferredFirst;
        rootCountAdjustment += missingPrefix;
        insertLogicalPrefix(missingPrefix);
    }

    // A cursor reaching the real newest boundary proves that this whole
    // context is a suffix, even when count-excluded roots make it larger than
    // our entire estimate. Reserve its missing prefix before validating the
    // exact placement, retaining an older guard until the oldest boundary is
    // also known. Non-boundary contexts use the free-run reservation below.
    if (reachedNewest) {
        const int minimumCount = contextCount + (reachedOldest ? 0 : 1);
        const int missingPrefix = minimumCount - static_cast<int>(postIds.size());
        if (missingPrefix > 0) {
            rootCountAdjustment += missingPrefix;
            insertLogicalPrefix(missingPrefix);
            if (exactFirstHint >= 0) {
                exactFirstHint += missingPrefix;
            }
        }
    }
    const int count = static_cast<int>(postIds.size());

    if (exactFirstHint < 0 && provisionalWindow.isValid()
        && provisionalWindow.targetPostId == targetPostId
        && provisionalWindow.postIds == ids
        && provisionalWindow.reachedOldest == reachedOldest
        && provisionalWindow.reachedNewest == reachedNewest) {
        return true;
    }

    ProvisionalWindow oldWindow = provisionalWindow;
    const int oldTargetIndex = oldWindow.isValid() && oldWindow.targetPostId == targetPostId
        ? indexOfPost(targetPostId) : -1;

    bool exactPlacement = false;
    int exactFirst = -1;
    const auto acceptExactFirst = [&](int candidate) {
        if (candidate < 0 || candidate + contextCount > count) {
            return false;
        }
        if (!exactPlacement) {
            exactPlacement = true;
            exactFirst = candidate;
            return true;
        }
        return exactFirst == candidate;
    };

    if (exactFirstHint >= 0 && !acceptExactFirst(exactFirstHint)) {
        qCWarning(lcTimelineChannel) << "invalid exact navigation context hint"
                                     << targetPostId << exactFirstHint;
        return false;
    }
    if (reachedOldest && !acceptExactFirst(0)) {
        qCWarning(lcTimelineChannel) << "conflicting oldest navigation context" << targetPostId;
        return false;
    }
    if (reachedNewest && !acceptExactFirst(count - contextCount)) {
        qCWarning(lcTimelineChannel) << "conflicting newest navigation context" << targetPostId;
        return false;
    }

    for (int offset = 0; offset < contextCount; ++offset) {
        const QString& id = ids.at(offset);
        const int existing = postIndexes.value(id, -1);
        if (existing < 0 || provisionalPostIds.contains(id)) {
            continue;
        }
        if (!acceptExactFirst(existing - offset)) {
            qCWarning(lcTimelineChannel) << "inconsistent authoritative context overlap"
                                         << targetPostId << id << existing << offset;
            return false;
        }
    }

    QVector<QString> next = postIds;
    if (!provisionalPostIds.isEmpty()) {
        for (int index = 0; index < next.size(); ++index) {
            if (provisionalPostIds.contains(next.at(index))) {
                next[index].clear();
            }
        }
    }

    int first = -1;
    if (exactPlacement) {
        first = exactFirst;
        for (int offset = 0; offset < contextCount; ++offset) {
            const QString& existing = next.at(first + offset);
            if (!existing.isEmpty() && existing != ids.at(offset)) {
                qCWarning(lcTimelineChannel) << "authoritative navigation context collision"
                                             << targetPostId << first + offset
                                             << existing << ids.at(offset);
                return false;
            }
        }
    } else {
        const int preferredTarget = oldTargetIndex >= 0
            ? oldTargetIndex : estimateIndexForPost(*target);
        const int preferredFirst = preferredTarget - targetOffset;

        // A provisional island may never become numerically adjacent to an
        // independently discovered island. Non-boundary sides keep one empty
        // logical slot until a cursor overlap/continuation proves adjacency.
        const auto guards = ChannelGapReconciliation::provisionalGuards(
            reachedOldest, reachedNewest);
        const int guardedCount = contextCount + guards.left + guards.right;
        const int guardedPreferredFirst = preferredFirst - guards.left;
        int guardedFirst = findFreeWindowFirst(
            next, guardedCount, guardedPreferredFirst);
        if (guardedFirst < 0) {
            // total_msg_count_root excludes some system posts (join/leave),
            // whereas the server cursor context contains all of them. The
            // current sparse count can therefore be smaller than the number
            // of real rows needed between two exact islands. Never drop the
            // fetched context or overwrite authoritative identities: enlarge
            // a chronologically compatible empty run by only the missing
            // number of slots, keeping its unknown-side guard positions.
            const BackendPost* firstPost =
                channel.postIdToPost.value(ids.first(), nullptr);
            const BackendPost* lastPost =
                channel.postIdToPost.value(ids.last(), nullptr);
            int bestEnd = -1;
            int bestMissing = std::numeric_limits<int>::max();
            int bestDistance = std::numeric_limits<int>::max();
            if (firstPost && lastPost) {
                for (int runFirst = 0; runFirst <= next.size();) {
                    int runEnd = runFirst;
                    while (runEnd < next.size() && next.at(runEnd).isEmpty()) {
                        ++runEnd;
                    }
                    const QString& predecessorId = runFirst > 0
                        ? next.at(runFirst - 1) : QString();
                    const QString& successorId = runEnd < next.size()
                        ? next.at(runEnd) : QString();
                    const BackendPost* predecessor =
                        channel.postIdToPost.value(predecessorId, nullptr);
                    const BackendPost* successor =
                        channel.postIdToPost.value(successorId, nullptr);
                    const bool ordered = (!predecessor
                        || predecessor->create_at <= firstPost->create_at)
                        && (!successor
                            || successor->create_at >= lastPost->create_at);
                    // Inserting inside an existing provisional island would
                    // split its postIds but leave its interval contiguous.
                    const bool splitsOldWindow = oldWindow.isValid()
                        && runEnd > oldWindow.first
                        && runEnd <= oldWindow.last();
                    if (ordered && !splitsOldWindow) {
                        const int missing = std::max(
                            0, guardedCount - (runEnd - runFirst));
                        const int distance = std::abs(
                            guardedPreferredFirst - runFirst);
                        if (missing < bestMissing
                            || (missing == bestMissing
                                && distance < bestDistance)) {
                            bestEnd = runEnd;
                            bestMissing = missing;
                            bestDistance = distance;
                        }
                    }
                    runFirst = runEnd < next.size() ? runEnd + 1
                                                    : next.size() + 1;
                }
            }
            if (bestEnd >= 0 && bestMissing > 0) {
                if (provisionalWindow.isValid()
                    && bestEnd <= provisionalWindow.first) {
                    provisionalWindow.first += bestMissing;
                    oldWindow.first += bestMissing;
                }
                rootCountAdjustment += bestMissing;
                insertEmptyLogicalSlots(bestEnd, bestMissing);
                next = postIds;
                for (int index = 0; index < next.size(); ++index) {
                    if (provisionalPostIds.contains(next.at(index))) {
                        next[index].clear();
                    }
                }
                const int adjustedPreferred = guardedPreferredFirst
                    + (bestEnd <= guardedPreferredFirst ? bestMissing : 0);
                guardedFirst = findFreeWindowFirst(
                    next, guardedCount, adjustedPreferred);
                qCDebug(lcTimelineChannel).nospace()
                    << "NAV_CONTEXT_RESERVE channel=" << channel.id
                    << " target=" << targetPostId
                    << " at=" << bestEnd
                    << " count=" << bestMissing
                    << " resultFirst=" << guardedFirst;
            }
        }
        if (guardedFirst < 0) {
            qCWarning(lcTimelineChannel)
                << "no free guarded provisional context span"
                << targetPostId << preferredFirst << contextCount
                << guards.left << guards.right;
            return false;
        }
        first = guardedFirst + guards.left;
    }

    for (int offset = 0; offset < contextCount; ++offset) {
        next[first + offset] = ids.at(offset);
    }

    // Filling empty slots is availability, not a remap. In particular, cursor
    // extensions must not re-publish the whole growing navigation island or
    // force two layout transactions for its old and new extents.
    int changedFirst = -1;
    int changedLast = -1;
    bool remapped = false;
    QVector<QPair<int, int>> availableRuns;
    int runFirst = -1;
    for (int index = 0; index < next.size(); ++index) {
        const bool changed = next.at(index) != postIds.at(index);
        if (changed) {
            if (changedFirst < 0) {
                changedFirst = index;
            }
            changedLast = index;
            remapped = remapped || !postIds.at(index).isEmpty();
        }
        if (changed && !next.at(index).isEmpty()) {
            if (runFirst < 0) {
                runFirst = index;
            }
        } else if (runFirst >= 0) {
            availableRuns.push_back(qMakePair(runFirst, index - 1));
            runFirst = -1;
        }
    }
    if (runFirst >= 0) {
        availableRuns.push_back(qMakePair(runFirst, static_cast<int>(next.size()) - 1));
    }

    postIds = std::move(next);
    rebuildIndex();

    if (exactPlacement) {
        provisionalPostIds.clear();
        provisionalWindow.clear();
    } else {
        provisionalPostIds.clear();
        for (const QString& id : ids) {
            provisionalPostIds.insert(id);
        }
        provisionalWindow.targetPostId = targetPostId;
        provisionalWindow.postIds = ids;
        provisionalWindow.first = first;
        provisionalWindow.reachedOldest = reachedOldest;
        provisionalWindow.reachedNewest = reachedNewest;
    }

    const int newLast = first + contextCount - 1;
    if (remapped) {
        mappingChanged(changedFirst, changedLast);
    }
    for (const auto& run : std::as_const(availableRuns)) {
        emit rangeAvailable(run.first, run.second);
    }

    qCDebug(lcTimelineChannel).nospace()
        << "NAV_CONTEXT target=" << targetPostId
        << " first=" << first
        << " last=" << newLast
        << " targetIndex=" << first + targetOffset
        << " exact=" << exactPlacement
        << " reachedOldest=" << reachedOldest
        << " reachedNewest=" << reachedNewest;
    return true;
}

void ChannelPostSource::seedCachedPosts()
{
    if (!hasRootCountEstimate || postIds.isEmpty()) {
        return;
    }

    const QVector<BackendPost*> cached = cachedRootPosts(channel);
    if (cached.isEmpty()) {
        return;
    }

    // BackendChannel::posts is a residency cache, not a contiguous timeline.
    // A permalink load can leave an old context island resident at the same time
    // as the real newest tail. Treating every cached root as one adjacent suffix
    // gives those islands false authoritative indices and makes the subsequent
    // server navigation context conflict with itself. Only the newest identity
    // is intrinsically placeable here; PostRepository::loadCachedChannelTail
    // hydrates a genuinely contiguous cached suffix on the next event-loop turn.
    BackendPost* newest = cached.last();
    if (!newest || (channel.last_root_post_at != 0
                    && newest->create_at < channel.last_root_post_at)) {
        return;
    }

    const int index = static_cast<int>(postIds.size()) - 1;
    postIds[index] = newest->id;
    rebuildIndex();
    emit rangeAvailable(index, index);
}

void ChannelPostSource::seedUnknownNewestPost()
{
    if (hasRootCountEstimate || channel.last_root_post_at == 0) {
        return;
    }

    const QVector<BackendPost*> cached = cachedRootPosts(channel);
    if (cached.isEmpty()) {
        return;
    }

    BackendPost* newest = cached.last();
    if (!newest || newest->create_at < channel.last_root_post_at) {
        return;
    }

    postIds.push_back(newest->id);
    rebuildIndex();
}

void ChannelPostSource::hydrateCachedTail()
{
    if (!channelGuard)
        return;
    if (!hasRootCountEstimate || postIds.isEmpty()) {
        return;
    }

    PostRepository& repository = repository_;
    repository.recordChannelOpened(channel.id);
    if (startupTailHandled) return;
    QPointer<ChannelPostSource> guard(this);
    repository.loadCachedChannelTail(
        channel, ServerPageSize,
        [guard](const PostRepository::Page& result) {
            if (!guard || guard->startupTailHandled) {
                return;
            }
            if (!result.success || result.postIds.isEmpty()
                || guard->provisionalWindow.isValid()) {
                // A cache miss/stale navigation state is not evidence that the
                // resident source is current. Always validate the real server
                // tail; a pending viewport request can supply the same proof.
                guard->validateStartupTail();
                return;
            }

            BackendPost* newest = guard->channel.postIdToPost.value(
                result.postIds.last(), nullptr);
            if (!newest || (guard->channel.last_root_post_at != 0
                            && newest->create_at != guard->channel.last_root_post_at)) {
                qCDebug(lcTimelineChannel).nospace()
                    << "CACHE_TAIL_SKIP channel=" << guard->channel.id
                    << " reason=newest-mismatch cached="
                    << (newest ? newest->create_at : 0)
                    << " channel=" << guard->channel.last_root_post_at;
                guard->validateStartupTail();
                return;
            }

            const int usableCount = std::min(
                static_cast<int>(result.postIds.size()),
                static_cast<int>(guard->postIds.size()));
            if (usableCount <= 0) {
                return;
            }
            const QStringList ids = result.postIds.mid(
                result.postIds.size() - usableCount);
            const int first = static_cast<int>(guard->postIds.size()) - usableCount;

            // A cache window may fill empty startup slots, but it may not move
            // or overwrite an identity the source already mapped independently.
            for (int offset = 0; offset < usableCount; ++offset) {
                const int target = first + offset;
                const QString& id = ids.at(offset);
                const int existingIndex = guard->indexOfPost(id);
                if ((existingIndex >= 0 && existingIndex != target)
                    || (!guard->postIds.at(target).isEmpty()
                        && guard->postIds.at(target) != id)) {
                    qCDebug(lcTimelineChannel).nospace()
                        << "CACHE_TAIL_SKIP channel=" << guard->channel.id
                        << " reason=identity-collision target=" << target
                        << " id=" << id;
                    guard->validateStartupTail();
                    return;
                }
            }

            for (const QString& id : ids) {
                if (guard->indexOfPost(id) < 0) {
                    guard->provisionalPostIds.insert(id);
                }
            }
            const ExactWindowMutation mutation = guard->assignExactWindow(first, ids);
            guard->publishExactWindow(mutation);
            qCDebug(lcTimelineChannel).nospace()
                << "CACHE_TAIL_HYDRATE channel=" << guard->channel.id
                << " first=" << first
                << " last=" << (first + usableCount - 1)
                << " count=" << usableCount;
            guard->validateStartupTail();
        });
}

void ChannelPostSource::resyncAfterReconnect()
{
    if (!channelGuard || !repository_.online())
        return;
    if (_recoveryInFlight) {
        _recoveryPending = true;
        return;
    }

    // The last mapped root is a semantic cursor: it proves which messages we
    // already knew before sleep. A page-zero request alone can overwrite rows
    // when the server's total_msg_count_root estimate was not refreshed.
    QString cursor;
    for (int i = static_cast<int>(postIds.size()) - 1; i >= 0; --i) {
        const QString& candidate = postIds.at(i);
        if (candidate.isEmpty()) continue;
        if (provisionalPostIds.contains(candidate)) {
            // A provisional permalink window is not an authoritative newest
            // edge, so let the existing server-page reconciliation handle it.
            validateCachedTail();
            return;
        }
        cursor = candidate;
        break;
    }

    if (cursor.isEmpty()) {
        validateCachedTail();
        return;
    }

    _recoveryInFlight = true;
    resyncAfterCursor(cursor);
}

void ChannelPostSource::resyncAfterCursor(const QString& cursor)
{
    if (!channelGuard || !repository_.online()) {
        _recoveryInFlight = false;
        _recoveryPending = false;
        return;
    }
    QPointer<ChannelPostSource> guard(this);
    repository_.loadChannelAfter(
        channel, cursor, ServerPageSize,
        [guard, cursor](const PostRepository::Page& result) {
            if (!guard) return;

            if (result.success && !result.postIds.isEmpty()) {
                const int anchor = guard->indexOfPost(cursor);
                if (anchor >= 0) {
                    const int start = anchor + 1;
                    const int required = start + static_cast<int>(result.postIds.size());
                    // The HTTP page may update channel metadata and reserve
                    // empty logical slots first. Reuse those slots; only grow
                    // the real tail if the server cursor proves more replies.
                    if (required > guard->itemCount()) {
                        guard->resizeLogicalTail(required);
                    }
                    guard->publishExactWindow(
                        guard->assignExactWindow(start, result.postIds));
                }
            }

            // One bounded request at a time. A full page might have more posts
            // after its final identity; continue using that exact server cursor.
            const QString last = result.postIds.isEmpty()
                ? QString() : result.postIds.last();
            if (result.success && result.postIds.size() == ServerPageSize
                && !last.isEmpty() && last != cursor) {
                QTimer::singleShot(100, guard.data(), [guard, last] {
                    if (guard) guard->resyncAfterCursor(last);
                });
                return;
            }

            guard->_recoveryInFlight = false;
            if (result.success) guard->validateCachedTail();
            if (guard->_recoveryPending) {
                guard->_recoveryPending = false;
                QTimer::singleShot(0, guard.data(), [guard] {
                    if (guard) guard->resyncAfterReconnect();
                });
            }
        });
}

void ChannelPostSource::validateStartupTail()
{
    if (startupTailHandled)
        return;
    if (tailPageRequests) {
        startupValidationDeferred = true;
        return;
    }
    validateCachedTail();
}

void ChannelPostSource::validateCachedTail()
{
    if (!channelGuard || !repository_.online())
        return;
    QPointer<ChannelPostSource> guard(this);
    repository_.loadChannelPage(
        channel, 0, ServerPageSize,
        [guard](const PostRepository::Page& result) {
            if (!guard || !result.success) {
                return;
            }
            guard->startupTailHandled = true;
            if (result.postIds.isEmpty()) {
                guard->reconcileRootCount(0);
                return;
            }
            guard->placePage(0, result.postIds, result.prevPostId);
        });
}

void ChannelPostSource::retireDeletedPost(const QString& postId)
{
    const int index = indexOfPost(postId);
    if (index < 0) {
        return;
    }

    if (hasRootCountEstimate) {
        --rootCountAdjustment;
    }
    removeLogicalRange(index, 1);
}

void ChannelPostSource::removeLogicalRange(int first, int count)
{
    first = std::max(0, std::min(first, static_cast<int>(postIds.size())));
    count = std::max(0, std::min(count, static_cast<int>(postIds.size()) - first));
    if (count == 0) {
        return;
    }

    const int last = first + count - 1;
    boundaryRequestGate.invalidateCoverage();

    if (provisionalWindow.isValid()) {
        const int oldFirst = provisionalWindow.first;
        const int oldLast = provisionalWindow.last();
        const int removedBeforeWindow = first < oldFirst
            ? std::min(count, oldFirst - first) : 0;
        const int overlapFirst = std::max(first, oldFirst);
        const int overlapLast = std::min(last, oldLast);

        if (overlapFirst <= overlapLast) {
            const int offset = overlapFirst - oldFirst;
            const int overlapCount = overlapLast - overlapFirst + 1;
            const QStringList removedIds = provisionalWindow.postIds.mid(offset, overlapCount);
            const bool targetRemoved = removedIds.contains(provisionalWindow.targetPostId);
            for (const QString& id : removedIds) {
                provisionalPostIds.remove(id);
            }
            for (int i = 0; i < overlapCount; ++i) {
                provisionalWindow.postIds.removeAt(offset);
            }
            provisionalWindow.first -= removedBeforeWindow;
            if (targetRemoved || provisionalWindow.postIds.isEmpty()) {
                provisionalWindow.clear();
            }
        } else if (last < oldFirst) {
            provisionalWindow.first -= count;
        }
    }

    for (int index = first; index <= last; ++index) {
        provisionalPostIds.remove(postIds.at(index));
    }
    eraseLogicalSlots(first, count);
}

void ChannelPostSource::placePage(int page, const QStringList& chronologicalIds,
                                  const QString& prevPostId)
{
    if (!hasRootCountEstimate || postIds.isEmpty() || chronologicalIds.isEmpty()) {
        return;
    }

    const int returned = static_cast<int>(chronologicalIds.size());

    // The predecessor cursor is stronger than the count estimate: reserve
    // its still-unloaded position before publishing/filtering the page. This
    // keeps ordinary viewport demand alive at an underestimated oldest edge,
    // including when the entire response is rejected by a projection. No
    // transport is started until the view actually demands that position.
    if (!prevPostId.isEmpty()) {
        ensureMinimumRootCount(page * ServerPageSize + returned + 1);
    } else if (returned < ServerPageSize) {
        reconcileRootCount(page * ServerPageSize + returned);
    } else {
        // Page zero can be sized to a viewport larger than the absolute-page
        // unit; all returned identities still need their own logical slots.
        ensureMinimumRootCount(page * ServerPageSize + returned);
    }

    const int first = std::max(0,
        static_cast<int>(postIds.size()) - page * ServerPageSize - returned);

    const int count = std::min(returned,
                               static_cast<int>(postIds.size()) - first);
    if (count <= 0) {
        return;
    }

    const QStringList pageIds = chronologicalIds.mid(0, count);
    const int pageLast = first + count - 1;

    // A provisional navigation island has semantic authority until an absolute
    // page proves where that island belongs. Reconcile the whole context before
    // publishing page identities; never overwrite the island by numeric slot.
    if (provisionalWindow.isValid()) {
        const ProvisionalWindow window = provisionalWindow;
        const auto exactMatch = ChannelGapReconciliation::matchBefore(
            first, pageIds, QString(), window.postIds);
        if (exactMatch.conflict) {
            qCDebug(lcTimelineChannel).nospace()
                << "NAV_PAGE_DEFER page=" << page
                << " first=" << first
                << " last=" << pageLast
                << " reason=inconsistent-identity-overlap";
            return;
        }

        const auto decision = ChannelGapReconciliation::absolutePageDecision(
            first, pageLast, window.first, window.last(), exactMatch.isExact());
        if (decision == ChannelGapReconciliation::AbsolutePageDecision::Reconcile) {
            if (!placeNavigationContext(window.targetPostId, window.postIds,
                                        window.reachedOldest, window.reachedNewest,
                                        exactMatch.first)) {
                qCDebug(lcTimelineChannel).nospace()
                    << "NAV_PAGE_DEFER page=" << page
                    << " first=" << first
                    << " last=" << pageLast
                    << " reason=context-conflict";
                return;
            }
        } else if (decision == ChannelGapReconciliation::AbsolutePageDecision::Defer) {
            qCDebug(lcTimelineChannel).nospace()
                << "NAV_PAGE_DEFER page=" << page
                << " first=" << first
                << " last=" << pageLast
                << " reason=unproven-numeric-contact";
            return;
        }
    }

    for (const QString& id : pageIds) {
        provisionalPostIds.remove(id);
    }

    // Re-fetching an already known page is deliberately a no-op. The shared
    // publisher emits nothing unless the identity mapping actually changed.
    publishExactWindow(assignExactWindow(first, pageIds));
}

void ChannelPostSource::prependDiscovered(const QStringList& chronologicalIds)
{
    if (chronologicalIds.isEmpty()) {
        return;
    }

    const int inserted = static_cast<int>(chronologicalIds.size());
    insertEmptyLogicalSlots(0, inserted);
    publishExactWindow(assignExactWindow(0, chronologicalIds));
}

void ChannelPostSource::appendTransientPost(const BackendPost& post)
{
    if (post.id.isEmpty() || post.hidden || !post.root_id.isEmpty()
        || indexOfPost(post.id) >= 0) {
        return;
    }

    // The WebSocket event proves semantic newest ordering, but not an absolute
    // rank derived from potentially stale total_msg_count_root. Keep the ID so
    // the source knows its cache is incomplete, and mark it provisional until a
    // real /posts page confirms the body/rank.
    const int index = static_cast<int>(postIds.size());
    postIds.push_back(post.id);
    provisionalPostIds.insert(post.id);
    rebuildIndex();

    qCDebug(lcTimelineChannel).nospace()
        << "TRANSIENT_LIVE_TAIL channel=" << channel.id
        << " post=" << post.id
        << " index=" << index
        << " count=" << postIds.size();

    // Publish count only after the semantic identity is installed. Consumers
    // can immediately see that the new row exists but is unavailable, which
    // causes normal range loading to rehydrate it from the server.
    emit itemCountChanged(static_cast<int>(postIds.size()));
}

void ChannelPostSource::appendLivePost(BackendPost& post)
{
    if (post.hidden || !post.root_id.isEmpty()) {
        return;
    }

    const int existing = indexOfPost(post.id);
    if (existing >= 0) {
        // Duplicate HTTP/WebSocket delivery changes data, not logical identity.
        return;
    }

    int count = hasRootCountEstimate ? currentLogicalCount() : static_cast<int>(postIds.size()) + 1;
    if (count <= postIds.size()) {
        count = static_cast<int>(postIds.size()) + 1;
    }
    resizeLogicalTail(count);
    const int index = count - 1;
    publishExactWindow(assignExactWindow(index, QStringList { post.id }));
}

} // namespace Mattermost
