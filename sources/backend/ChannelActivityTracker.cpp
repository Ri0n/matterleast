/**
 * @file ChannelActivityTracker.cpp
 * @brief Tracks recent and unread channel activity independently of the UI.
 */

#include "ChannelActivityTracker.h"

#include <algorithm>

namespace Mattermost {

bool ChannelActivityTracker::recordReadRoot(const QString& channelId, const QString& id, quint64 createdAt)
{
    auto it = entries.find(channelId);
    if (it == entries.end() || !it->rootUnreadMode || it->membershipNeedsRebase
        || id.isEmpty() || createdAt <= it->lastViewedAt || it->readRoots.contains(id))
        return false;
    it->readRoots.insert(id, createdAt);
    return true;
}

ChannelActivityTracker::ReadRoots ChannelActivityTracker::readRoots(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    return it != entries.cend() && it->rootUnreadMode ? it->readRoots : ReadRoots{};
}

void ChannelActivityTracker::clear()
{
    entries.clear();
}

void ChannelActivityTracker::beginMembershipEpoch()
{
    for (auto& entry : entries) {
        entry.membershipNeedsRebase = entry.tracked;
    }
}

QJsonObject ChannelActivityTracker::sidebarMembership(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !it->membershipInitialized)
        return {};
    QJsonObject data{{"channel_id", channelId}, {"last_viewed_at", double(it->serverLastViewedAt)},
        {"urgent_mention_count", double(it->urgentMentionCount)},
        {"msg_count", double(it->readMessageCount)}, {"mention_count", double(it->mentionCount)},
        {"notify_props", QJsonObject{{"mark_unread", it->muted ? QStringLiteral("mention") : QStringLiteral("all")}}}};
    if (it->hasReadRootMessageCount)
        data.insert("msg_count_root", double(it->readRootMessageCount));
    if (it->hasRootMentionCount)
        data.insert("mention_count_root", double(it->rootMentionCount));
    return data;
}

void ChannelActivityTracker::setMembership(const QString& channelId, uint64_t lastViewedAt,
                                           uint64_t readMessageCount, uint64_t readRootMessageCount,
                                           bool hasReadRootMessageCount, uint64_t mentionCount,
                                           uint64_t rootMentionCount, bool hasRootMentionCount,
                                           bool muted, uint64_t urgentMentionCount)
{
    if (channelId.isEmpty()) {
        return;
    }

    Entry& entry = entries[channelId];
    if (entry.membershipNeedsRebase) {
        // The old session may have missed set_unread or a read acknowledgement.
        // Its optimistic credits and runtime flags cannot constrain a new snapshot.
        Entry baseline;
        baseline.lastActivityAt = entry.lastActivityAt;
        baseline.approximateViewAt = entry.approximateViewAt;
        baseline.openTimeAt = entry.openTimeAt;
        entry = baseline;
    }
    const uint64_t previousLastViewedAt = entry.lastViewedAt;
    const uint64_t previousReadMessageCount = entry.readMessageCount;
    const uint64_t previousReadRootMessageCount = entry.readRootMessageCount;

    // The all-channel membership request is asynchronous and can complete after
    // a newer local/server read acknowledgement. Read counters were already
    // monotonic, but blindly copying mention_count from that older snapshot
    // could resurrect an already-read channel/DM/GM. Treat mention metadata as
    // part of the same read watermark: an older watermark may fill no state in.
    const bool staleMembership = entry.membershipInitialized
        && (lastViewedAt < previousLastViewedAt
            || readMessageCount < previousReadMessageCount
            || (hasReadRootMessageCount && entry.rootMembershipInitialized
                && readRootMessageCount < previousReadRootMessageCount));

    entry.lastViewedAt = std::max(previousLastViewedAt, lastViewedAt);
    entry.serverLastViewedAt = std::max(entry.serverLastViewedAt, lastViewedAt);
    entry.pruneRoots();

    if (entry.membershipInitialized
        && readMessageCount > previousReadMessageCount
        && entry.pendingOwnMessageCount > 0) {
        const uint64_t acknowledged = readMessageCount - previousReadMessageCount;
        entry.pendingOwnMessageCount -= std::min(entry.pendingOwnMessageCount, acknowledged);
    }
    entry.readMessageCount = std::max(previousReadMessageCount, readMessageCount);
    entry.membershipInitialized = true;

    if (hasReadRootMessageCount) {
        if (entry.rootMembershipInitialized
            && readRootMessageCount > previousReadRootMessageCount
            && entry.pendingOwnRootMessageCount > 0) {
            const uint64_t acknowledged = readRootMessageCount - previousReadRootMessageCount;
            entry.pendingOwnRootMessageCount -= std::min(
                entry.pendingOwnRootMessageCount, acknowledged);
        }
        entry.readRootMessageCount = std::max(
            previousReadRootMessageCount, readRootMessageCount);
        entry.hasReadRootMessageCount = true;
        entry.rootMembershipInitialized = true;
    }

    if (!staleMembership) {
        entry.urgentMentionCount = urgentMentionCount;
        entry.liveRootMentions = entry.liveReplyMentions = 0;
        entry.mentionCount = mentionCount;
        entry.rootMentionCount = rootMentionCount;
        entry.hasRootMentionCount = hasRootMentionCount;
    }
    entry.muted = muted;
    entry.tracked = true;
}

void ChannelActivityTracker::reconcileObservedActivity(const QString& channelId)
{
    auto it = entries.find(channelId);
    if (it == entries.end() || !it->membershipInitialized
        || it->serverLastViewedAt < it->lastActivityAt)
        return;
    // A confirmed server read watermark covers the locally observed events.
    // For CRT, replies retain their separate runtime state until acknowledged.
    it->runtimeUnreadActivity = false;
    it->runtimeUrgent = false;
    it->liveRootMentions = 0;
    it->runtimeMentioned = false;
    if (!it->rootUnreadMode) {
        it->runtimeReplyUnreadActivity = false;
        it->runtimeReplyUrgent = false;
        it->liveReplyMentions = 0;
        it->runtimeReplyMentioned = false;
    }
}

void ChannelActivityTracker::synchronizeChannel(const QString& channelId, uint64_t lastPostAt,
                                                uint64_t totalMessageCount,
                                                uint64_t totalRootMessageCount,
                                                bool hasTotalRootMessageCount,
                                                bool useCollapsedThreads, uint64_t lastRootAt)
{
    auto it = entries.find(channelId);
    if (it == entries.end() || !it->tracked) {
        return;
    }

    Entry& entry = it.value();
    entry.lastActivityAt = std::max(entry.lastActivityAt, lastPostAt);

    entry.rootUnreadMode = useCollapsedThreads
        && entry.hasReadRootMessageCount
        && hasTotalRootMessageCount;
    if (!entry.rootUnreadMode) {
        entry.liveRoots.clear();
        entry.rootSnapshotAt = 0;
        entry.observedRootTotal = 0;
    } else if (totalRootMessageCount >= entry.observedRootTotal) {
        entry.observedRootTotal = totalRootMessageCount;
        // A newer timestamp alone can come from a reply or a locally
        // accepted post. Retire IDs only when the counter has caught up.
        if (lastRootAt > entry.rootSnapshotAt) {
            entry.rootSnapshotAt = lastRootAt;
            for (auto root = entry.liveRoots.begin(); root != entry.liveRoots.end();) {
                if (root.value() < lastRootAt)
                    root = entry.liveRoots.erase(root);
                else
                    ++root;
            }
        }
    }
    const uint64_t readCount = entry.rootUnreadMode
        ? entry.readRootMessageCount : entry.readMessageCount;
    const uint64_t ownReadCredit = entry.rootUnreadMode
        ? entry.pendingOwnRootMessageCount : entry.pendingOwnMessageCount;
    const uint64_t totalCount = entry.rootUnreadMode
        ? entry.observedRootTotal : totalMessageCount;

    // Own posts are already read from the user's point of view even when a
    // membership snapshot still carries the pre-send msg_count. Count only the
    // part of the server gap that cannot be explained by locally observed own
    // posts. Runtime foreign-post state remains independent and therefore still
    // wins if another user's post arrived before or after the own post.
    entry.serverUnreadActivity = totalCount > readCount
        && totalCount - readCount > ownReadCredit;
    entry.serverMentioned = entry.rootUnreadMode && entry.hasRootMentionCount
        ? entry.rootMentionCount > 0
        : entry.mentionCount > 0;
}

void ChannelActivityTracker::recordPost(const QString& channelId, uint64_t createdAt, bool ownPost,
                                        bool threadReply, bool mentioned, const QString& postId, bool urgent)
{
    if (channelId.isEmpty()) {
        return;
    }

    Entry& entry = entries[channelId];
    entry.membershipNeedsRebase = false;
    entry.tracked = true;
    entry.lastActivityAt = std::max(entry.lastActivityAt, createdAt);

    if (!threadReply && entry.rootUnreadMode && !postId.isEmpty()) {
        if (entry.liveRoots.contains(postId) || createdAt <= entry.lastViewedAt)
            return;
        if (createdAt > entry.rootSnapshotAt
            || (createdAt == entry.rootSnapshotAt && !entry.liveRoots.isEmpty())) {
            entry.liveRoots.insert(postId, createdAt);
            entry.observedRootTotal = std::max(entry.observedRootTotal,
                entry.readRootMessageCount + entry.pendingOwnRootMessageCount) + 1;
        }
    }

    if (ownPost) {
        // Credit an own post only when it can be anchored to a known absolute
        // read counter. Before the first membership snapshot there is no safe
        // way to distinguish a stale count from one that already includes this
        // post, and carrying an unanchored credit could hide a later real unread.
        if (entry.membershipInitialized) {
            ++entry.pendingOwnMessageCount;
        }
        if (!threadReply && entry.rootMembershipInitialized) {
            ++entry.pendingOwnRootMessageCount;
        }
        return;
    }

    // Preserve both runtime domains. Whether reply activity belongs to the
    // parent is decided by the same root-counter mode as server unread
    // state, so a late membership/channel snapshot can safely change the
    // selected domain without losing or inventing WS activity.
    if (mentioned) {
        if (threadReply) {
            ++entry.liveReplyMentions;
            entry.runtimeReplyUrgent |= urgent;
            entry.runtimeReplyMentioned = true;
        } else {
            ++entry.liveRootMentions;
            entry.runtimeUrgent |= urgent;
            entry.runtimeMentioned = true;
        }
    }

    if (threadReply) {
        entry.runtimeReplyUnreadActivity = true;
    } else {
        entry.runtimeUnreadActivity = true;
    }
}

void ChannelActivityTracker::recordViewed(const QString& channelId, uint64_t viewedAt,
                                          uint64_t totalMessageCount,
                                          uint64_t totalRootMessageCount,
                                          bool hasTotalRootMessageCount)
{
    if (channelId.isEmpty()) {
        return;
    }

    Entry& entry = entries[channelId];
    entry.membershipNeedsRebase = false;
    entry.tracked = true;
    entry.lastViewedAt = std::max(entry.lastViewedAt, viewedAt);
    entry.readRoots.clear();
    entry.liveRoots.clear();
    entry.rootSnapshotAt = std::max(entry.rootSnapshotAt, entry.lastViewedAt);
    entry.observedRootTotal = hasTotalRootMessageCount
        ? std::max(entry.observedRootTotal, totalRootMessageCount) : 0;

    if (entry.rootUnreadMode) {
        // A root-only channel acknowledgement consumes only the parent/root
        // domain. Keep all-message counters and reply runtime activity intact:
        // they still belong to followed threads and must become visible again
        // if root counters later become unavailable and fallback semantics apply.
        if (hasTotalRootMessageCount) {
            entry.readRootMessageCount = std::max(
                entry.readRootMessageCount, entry.observedRootTotal);
            entry.hasReadRootMessageCount = true;
            entry.rootMembershipInitialized = true;
            entry.pendingOwnRootMessageCount = 0;
        }
        entry.urgentMentionCount = 0;
        entry.rootMentionCount = 0;
        entry.serverUnreadActivity = false;
        entry.runtimeUnreadActivity = false;
        entry.serverMentioned = false;
        entry.runtimeUrgent = false;
        entry.liveRootMentions = 0;
        entry.runtimeMentioned = false;
        return;
    }

    entry.readMessageCount = std::max(entry.readMessageCount, totalMessageCount);
    entry.membershipInitialized = true;
    entry.pendingOwnMessageCount = 0;
    if (hasTotalRootMessageCount) {
        entry.readRootMessageCount = std::max(entry.readRootMessageCount, totalRootMessageCount);
        entry.hasReadRootMessageCount = true;
        entry.rootMembershipInitialized = true;
        entry.pendingOwnRootMessageCount = 0;
    }

    entry.mentionCount = 0;
    entry.urgentMentionCount = 0;
    entry.rootMentionCount = 0;
    entry.serverUnreadActivity = false;
    entry.runtimeUnreadActivity = false;
    entry.runtimeReplyUnreadActivity = false;
    entry.serverMentioned = false;
    entry.runtimeUrgent = false;
    entry.liveRootMentions = 0;
    entry.runtimeMentioned = false;
    entry.runtimeReplyUrgent = false;
    entry.liveReplyMentions = 0;
    entry.runtimeReplyMentioned = false;
}

void ChannelActivityTracker::recordServerViewed(
    const QString& channelId, uint64_t viewedAt,
    uint64_t totalMessageCount, uint64_t totalRootMessageCount,
    bool hasTotalRootMessageCount)
{
    if (channelId.isEmpty()) {
        return;
    }
    recordViewed(channelId, viewedAt, totalMessageCount, totalRootMessageCount,
                 hasTotalRootMessageCount);
    Entry& entry = entries[channelId];
    entry.serverLastViewedAt = std::max(entry.serverLastViewedAt, viewedAt);
}

void ChannelActivityTracker::markUnread(const QString& channelId,
                                        uint64_t lastViewedAt,
                                        uint64_t readMessageCount,
                                        uint64_t readRootMessageCount,
                                        bool hasReadRootMessageCount,
                                        uint64_t mentionCount,
                                        uint64_t rootMentionCount,
                                        bool hasRootMentionCount, bool checkpoint, uint64_t urgentMentionCount)
{
    if (channelId.isEmpty()) {
        return;
    }

    Entry& entry = entries[channelId];
    entry.membershipNeedsRebase = false;
    entry.tracked = true;

    // Unlike ordinary membership refreshes, set_unread is explicitly allowed
    // to move the user's read watermark backwards. It also supersedes any
    // optimistic own-post credits from the old watermark.
    entry.lastViewedAt = lastViewedAt;
    if (checkpoint)
        entry.pruneRoots();
    else
        entry.readRoots.clear();
    entry.serverLastViewedAt = lastViewedAt;
    entry.readMessageCount = readMessageCount;
    entry.membershipInitialized = true;
    entry.pendingOwnMessageCount = 0;
    if (hasReadRootMessageCount) {
        entry.readRootMessageCount = readRootMessageCount;
        entry.hasReadRootMessageCount = true;
        entry.rootMembershipInitialized = true;
    }
    entry.pendingOwnRootMessageCount = 0;

    entry.urgentMentionCount = urgentMentionCount;
    entry.mentionCount = mentionCount;
    entry.rootMentionCount = rootMentionCount;
    entry.hasRootMentionCount = hasRootMentionCount;
    entry.serverUnreadActivity = true;
    entry.runtimeUnreadActivity = false;
    entry.runtimeReplyUnreadActivity = false;
    entry.serverMentioned = entry.rootUnreadMode && hasRootMentionCount
        ? rootMentionCount > 0
        : mentionCount > 0;
    entry.runtimeUrgent = false;
    entry.liveRootMentions = 0;
    entry.runtimeMentioned = false;
    entry.runtimeReplyUrgent = false;
    entry.liveReplyMentions = 0;
    entry.runtimeReplyMentioned = false;
}

void ChannelActivityTracker::setRecencyTimes(const QString& channelId, uint64_t approximateViewAt,
                                             uint64_t openTimeAt)
{
    if (channelId.isEmpty()) {
        return;
    }

    Entry& entry = entries[channelId];
    entry.approximateViewAt = std::max(entry.approximateViewAt, approximateViewAt);
    entry.openTimeAt = std::max(entry.openTimeAt, openTimeAt);
}

void ChannelActivityTracker::setOpenTime(const QString& channelId, uint64_t openTimeAt)
{
    if (channelId.isEmpty()) {
        return;
    }
    entries[channelId].openTimeAt = std::max(entries[channelId].openTimeAt, openTimeAt);
}

void ChannelActivityTracker::setMentioned(const QString& channelId, bool mentioned)
{
    auto it = entries.find(channelId);
    if (it == entries.end()) {
        return;
    }

    it->membershipNeedsRebase = false;
    if (mentioned) {
        it->runtimeMentioned = true;
    } else {
        it->urgentMentionCount = 0;
        it->mentionCount = 0;
        it->rootMentionCount = 0;
        it->serverMentioned = false;
        it->runtimeUrgent = false;
        it->liveRootMentions = 0;
        it->runtimeMentioned = false;
        it->runtimeReplyUrgent = false;
        it->liveReplyMentions = 0;
        it->runtimeReplyMentioned = false;
    }
}

void ChannelActivityTracker::setMuted(const QString& channelId, bool muted)
{
    auto it = entries.find(channelId);
    if (it == entries.end()) {
        return;
    }
    it->muted = muted;
}

bool ChannelActivityTracker::isTracked(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    return it != entries.cend() && it->tracked;
}

bool ChannelActivityTracker::isUnread(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !it->tracked) {
        return false;
    }

    const Entry& entry = it.value();
    const bool mentioned = entry.serverMentioned || entry.runtimeMentioned
        || (!entry.rootUnreadMode && entry.runtimeReplyMentioned);
    const bool unreadActivity = entry.serverUnreadActivity || entry.runtimeUnreadActivity
        || (!entry.rootUnreadMode && entry.runtimeReplyUnreadActivity);
    return mentioned || (!entry.muted && unreadActivity);
}

uint64_t ChannelActivityTracker::unreadCount(const QString& channelId,
                                             uint64_t totalMessages,
                                             uint64_t totalRootMessages,
                                             bool rootsOnly) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !it->tracked) {
        return 0;
    }
    const Entry& entry = *it;
    const bool useRootCounts = (rootsOnly && entry.hasReadRootMessageCount)
        || entry.rootUnreadMode;
    const uint64_t total = entry.rootUnreadMode
        ? std::max(totalRootMessages, entry.observedRootTotal)
        : useRootCounts ? totalRootMessages : totalMessages;
    const uint64_t read = useRootCounts
        ? entry.readRootMessageCount : entry.readMessageCount;
    const uint64_t ownCredit = useRootCounts
        ? entry.pendingOwnRootMessageCount : entry.pendingOwnMessageCount;
    if (total <= read) {
        return 0;
    }
    const uint64_t gap = total - read;
    return gap - std::min(gap, ownCredit);
}

uint64_t ChannelActivityTracker::unreadMentionCount(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !hasMention(channelId))
        return 0;
    const auto server = it->rootUnreadMode && it->hasRootMentionCount
        ? it->rootMentionCount : it->mentionCount;
    const auto live = it->liveRootMentions + (it->rootUnreadMode ? 0 : it->liveReplyMentions);
    return std::max<uint64_t>(1, (it->serverMentioned ? server : 0) + live);
}

bool ChannelActivityTracker::hasMention(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend()) {
        return false;
    }
    return it->serverMentioned || it->runtimeMentioned
        || (!it->rootUnreadMode && it->runtimeReplyMentioned);
}

bool ChannelActivityTracker::usesRootUnreadCounts(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    return it != entries.cend() && it->tracked && it->rootUnreadMode;
}

uint64_t ChannelActivityTracker::activityTime(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !it->tracked) {
        return 0;
    }

    return std::max(it->lastViewedAt, it->lastActivityAt);
}

uint64_t ChannelActivityTracker::lastMessageTime(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    return it != entries.cend() && it->tracked ? it->lastActivityAt : 0;
}

uint64_t ChannelActivityTracker::lastViewedTime(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !it->tracked) {
        return 0;
    }

    return it->lastViewedAt;
}

uint64_t ChannelActivityTracker::lastServerViewedTime(
    const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    return it == entries.cend() || !it->tracked ? 0 : it->serverLastViewedAt;
}

uint64_t ChannelActivityTracker::recentTime(const QString& channelId) const
{
    const auto it = entries.constFind(channelId);
    if (it == entries.cend() || !it->tracked) {
        return 0;
    }

    return std::max({it->lastViewedAt, it->approximateViewAt, it->openTimeAt});
}

} // namespace Mattermost
