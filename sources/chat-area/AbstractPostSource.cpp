#include "AbstractPostSource.h"

#include <algorithm>
#include <QTimer>

#include "backend/types/BackendPost.h"

namespace Mattermost {

void AbstractPostSource::setRecoveryDemand(bool requested)
{
    recoveryDemand_ = requested;
    scheduleRecovery();
}

void AbstractPostSource::requestRecovery()
{
    recoveryPending_ = true;
    scheduleRecovery();
}

void AbstractPostSource::scheduleRecovery()
{
    if (!recoveryDemand_ || !recoveryPending_ || recoveryScheduled_)
        return;
    recoveryScheduled_ = true;
    QTimer::singleShot(0, this, [this] {
        recoveryScheduled_ = false;
        if (!recoveryDemand_ || !recoveryPending_)
            return;
        recoveryPending_ = false;
        resyncAfterReconnect();
    });
}

QString AbstractPostSource::visibleNeighbourOfHiddenPost(const QString& postId) const
{
    if (postId.isEmpty() || indexOfPost(postId) >= 0)
        return {};
    const auto* history = authoritativeSource();
    const int target = history->indexOfPost(postId);
    if (target < 0)
        return {};

    // Prefer the next unread candidate, then look back without crossing gaps.
    for (int step : {1, -1}) {
        for (int row = target + step; row >= 0 && row < history->itemCount(); row += step) {
            const auto id = history->postIdAt(row);
            if (id.isEmpty() || !history->isAvailable(row))
                break;
            const int visible = indexOfPost(id);
            if (visible >= 0 && isAuthoritativeRow(visible) && isAvailable(visible))
                return id;
        }
    }
    return {};
}

quint64 AbstractPostSource::unreadCountAfter(quint64 serverCount, const QString& observedPostId,
                                            const QHash<QString, quint64>& readRoots,
                                            quint64 channelViewedAt) const
{
    if (!serverCount)
        return 0;
    const int index = observedPostId.isEmpty() ? -1 : indexOfPost(observedPostId);
    const BackendPost* observed = nullptr;
    // A real server post may still sit at an estimated index. Its distance
    // to the tail changes when the navigation window grows. Keep the server
    // span and deduct only contiguous local progress until placement is exact.
    if (index >= 0 && isAuthoritativeRow(index) && isPostPositionAuthoritative(observedPostId)) {
        const int remaining = std::max(0, authoritativeItemCount() - index - 1);
        serverCount = std::min(serverCount, static_cast<quint64>(remaining));
        observed = postAt(index);
    } else if (channelViewedAt && index >= 0 && isAuthoritativeRow(index)) {
        // Walk only the resident run ending at the viewport cursor. Never
        // count holes or infer distance across separately placed windows.
        for (int row = index; row >= 0 && serverCount; --row) {
            const auto* post = postAt(row);
            if (!post || post->create_at <= channelViewedAt
                || isPostPositionAuthoritative(post->id))
                break;
            if (post->root_id.isEmpty() && !post->isDeleted && !post->isOwnPost()
                && !readRoots.contains(post->id))
                --serverCount;
        }
    }
    // Never deduct a root already covered by the viewport cursor.
    for (auto it = readRoots.cbegin(); serverCount && it != readRoots.cend(); ++it) {
        if (!observed || it.value() > observed->create_at
            || (it.value() == observed->create_at && it.key() > observed->id))
            --serverCount;
    }
    return serverCount;
}

int AbstractPostSource::firstUnreadIndex(quint64 unreadCount, const QString& observedPostId,
                                         const QString& firstUnreadPostId,
                                         const QHash<QString, quint64>& readRoots) const
{
    // Locate the start using the full contiguous span, then skip only known reads.
    if (!readRoots.isEmpty()) {
        int row = firstUnreadIndex(unreadCount, observedPostId, firstUnreadPostId);
        while (row >= 0 && row < authoritativeItemCount() && readRoots.contains(postIdAt(row)))
            ++row;
        return row < authoritativeItemCount() ? row : -1;
    }
    const int count = authoritativeItemCount();
    if (!unreadCount || count <= 0)
        return -1;
    if (!observedPostId.isEmpty()) {
        const int index = indexOfPost(observedPostId);
        if (index >= 0 && index + 1 < count && isAuthoritativeRow(index + 1))
            return index + 1;
    }
    if (!firstUnreadPostId.isEmpty()) {
        const int index = indexOfPost(firstUnreadPostId);
        if (index >= 0 && isAuthoritativeRow(index))
            return index;
    }
    return count - static_cast<int>(std::min(static_cast<quint64>(count), unreadCount));
}

bool AbstractPostSource::isPostChronologicallyAfter(const BackendPost& lhs, const BackendPost& rhs)
{
    return lhs.create_at != rhs.create_at ? lhs.create_at > rhs.create_at : lhs.id > rhs.id;
}

BackendPost* AbstractPostSource::newestAuthoritativePost(const QVector<int>& indices,
    const std::function<bool(int)>& eligible, int& index) const
{
    index = -1;
    BackendPost* newest = nullptr;
    for (int row : indices) {
        if (!isAuthoritativeRow(row) || !eligible(row))
            continue;
        auto* post = postAt(row);
        if (post && !post->id.isEmpty() && (!newest || isPostChronologicallyAfter(*post, *newest))) {
            index = row;
            newest = post;
        }
    }
    return newest;
}

const BackendPost* AbstractPostSource::previousAvailablePost(int index) const
{
    if (index <= 0 || index >= itemCount() || !isAvailable(index)
        || !isAvailable(index - 1))
        return nullptr;
    return postAt(index - 1);
}

QPair<int, int> AbstractPostSource::nextAvailableRun(int first, int last,
    const std::function<bool(int)>& eligible) const
{
    first = std::max(0, first);
    last = std::min(itemCount() - 1, last);
    const auto ready = [&](int index) {
        return isAvailable(index) && (!eligible || eligible(index));
    };
    while (first <= last && !ready(first))
        ++first;
    if (first > last)
        return {-1, -1};
    int end = first;
    while (end < last && ready(end + 1))
        ++end;
    return {first, end};
}

} // namespace Mattermost
