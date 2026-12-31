#pragma once

#include <algorithm>
#include <array>
#include "Settings.h"
#include <optional>
#include <cstdint>

#include <QString>

namespace Mattermost {

// The Unread tab is a presentation union of the existing Following queue
// and unread public/private channels. These switches never change read state.
struct UnreadViewFilters {
    bool following = true;
    bool channels = true;
    bool muted = false;
    // Clients without a separate direct switch retain the combined filter.
    std::optional<bool> direct = std::nullopt;
    bool favorites = false;
    bool showDirect() const { return direct.value_or(following); }
};

inline bool includeFollowingInUnread(bool isThread, bool muted,
                                     const UnreadViewFilters& filters)
{
    // A followed thread is an explicit subscription even when its parent is
    // muted. Preserve the historical Following membership/visibility rules.
    return filters.following && (isThread || !muted || filters.muted);
}

inline bool includeChannelInUnread(bool isPublicOrPrivate, bool tracked,
                                   bool unread, bool muted,
                                   const UnreadViewFilters& filters)
{
    // Unread ownership comes from SidebarService, as in the Channels tree.
    // Mentions are separate Following thread/post rows, not necessarily a
    // Following conversation: filtering a mentioned channel here would hide
    // its other unread messages even while Channels still marks it unread.
    // The caller deduplicates c:<channelId> against Following conversations.
    // Muted remains an independent source, including muted DMs/GMs.
    if (!tracked || !unread) return false;
    if (muted) return filters.muted;
    return filters.channels && isPublicOrPrivate;
}

// The legacy flag is the high part of the group rank, independent of visual lines.
struct ActivityRule {
    int priority = 1;
    bool showFirst = false;
    int section = 0;
    int rank() const { return (showFirst ? 100 : 0) + priority; }
};
using ActivityOrder = std::array<ActivityRule, std::size(ActivitySettings)>;

// Resolve boundaries once per projection, including groups with no visible rows.
inline void assignActivitySections(ActivityOrder& order, int mask)
{
    std::array<ActivityRule*, std::tuple_size<ActivityOrder>::value> sorted {};
    for (size_t i = 0; i < order.size(); ++i)
        sorted[i] = &order[i];
    std::sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b) { return a->rank() > b->rank(); });
    int group = 0;
    int section = 0;
    for (size_t i = 0; i < sorted.size(); ++i) {
        if (i && sorted[i]->rank() != sorted[i - 1]->rank()) {
            if (mask >= 0 && (mask & (1 << group))) ++section;
            ++group;
        }
        sorted[i]->section = mask < 0 ? int(!sorted[i]->showFirst) : section;
    }
}

using ActivityMatches = std::array<bool, std::tuple_size<ActivityOrder>::value>;

struct UnreadSortKey {
    int priority = 0;
    std::uint64_t activityAt = 0;
    QString identity;
    bool showFirst = false;
    int section = 0;
};

inline UnreadSortKey unreadSortKey(const ActivityOrder& order, const ActivityMatches& matches,
                                   std::uint64_t activityAt, const QString& identity,
                                   std::uint64_t attentionSince = 0)
{
    UnreadSortKey key {1, activityAt, identity};
    const ActivityRule* best = nullptr;
    for (size_t i = 0; i < order.size(); ++i) {
        if (matches[i] && (!best || order[i].rank() > best->rank()))
            best = &order[i];
    }
    if (best) {
        key.priority = best->priority;
        key.showFirst = best->showFirst;
        key.section = best->section;
    } else {
        for (const auto& rule : order)
            key.section = qMax(key.section, rule.section);
    }
    if (key.showFirst && attentionSince)
        key.activityAt = attentionSince;
    return key;
}

inline bool unreadSortBefore(const UnreadSortKey& lhs, const UnreadSortKey& rhs)
{
    if (lhs.showFirst != rhs.showFirst)
        return lhs.showFirst;
    if (lhs.priority != rhs.priority)
        return lhs.priority > rhs.priority;
    if (lhs.activityAt != rhs.activityAt) {
        return lhs.activityAt > rhs.activityAt;
    }
    // A deterministic tie-breaker prevents rows with identical timestamps
    // from shuffling when the projection is refreshed.
    return lhs.identity < rhs.identity;
}

} // namespace Mattermost
