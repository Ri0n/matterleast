#pragma once

#include "backend/FollowingModel.h"
#include <functional>
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/ChannelUnreadPostSelection.h"

namespace Mattermost {

/**
 * Return true when a server-provided resume target is already at or behind the
 * local viewport high-water mark.
 *
 * The server's unread cursor may lag behind local viewport progress until a
 * channel-view acknowledgement reaches it. Navigation must not use such a
 * stale fallback to move a Following/Attention conversation backwards.
 *
 * Use the resident timestamp or the matching /unread payload before admitting
 * a new body. A bare ID cannot be ordered without resolving its metadata.
 */
inline bool isStaleConversationResumeTarget(const FollowingModel::Entry& entry,
                                            const QString& postId,
                                            std::uint64_t createAt)
{
    if (!entry.hasLocalProgress() || postId.isEmpty() || !createAt)
        return false;
    if (createAt != entry.readThroughCreateAt)
        return createAt < entry.readThroughCreateAt;
    return postId <= entry.readThroughPostId;
}

// Ordinary Activity channels need not have a Following entry. Check
// the current acknowledgement even when the request started before it.
inline bool isStaleChannelUnreadTarget(std::uint64_t viewedAt, std::uint64_t createAt,
                                       const FollowingModel::Entry* entry, const QString& postId)
{
    return (viewedAt && createAt && createAt <= viewedAt)
        || (entry && isStaleConversationResumeTarget(*entry, postId, createAt));
}

/**
 * Find the oldest definitely unread root already resident in this channel.
 *
 * /posts/unread is not a root-only query: in CRT mode its short reply-only
 * window is not a safe target for parent DM navigation. When a new root is
 * already cached by the realtime path, navigate directly to that root so
 * normal semantic navigation can highlight it, without opening an old thread.
 *
 * Only message timestamps past both the channel's last-viewed boundary and
 * the local viewport high-water mark qualify. Do not infer unread status for
 * the user's own posts.
 */
inline QString firstCachedUnreadRootPostId(const BackendChannel& channel,
                                          std::uint64_t lastViewedAt,
                                          std::uint64_t readThroughCreateAt = 0,
                                          const QString& readThroughPostId = {},
                                          const QHash<QString, quint64>& readRoots = {})
{
    const BackendPost* result = nullptr;
    for (const auto& handle : channel.posts) {
        const BackendPost& post = *handle;
        if (post.id.isEmpty() || post.isDeleted || !post.root_id.isEmpty() || readRoots.contains(post.id)
            || post.isOwnPost() || post.create_at <= lastViewedAt
            || post.create_at < readThroughCreateAt
            || (post.create_at == readThroughCreateAt
                && post.id <= readThroughPostId)) {
            continue;
        }
        if (!result || post.create_at < result->create_at
            || (post.create_at == result->create_at && post.id < result->id)) {
            result = &post;
        }
    }
    return result ? result->id : QString();
}

// Resolve an existing Following cursor only when it obeys the channel's
// current CRT/root boundary. Offline navigation additionally requires a
// cached post, since no resolver can retrieve a missing one.
inline QString followingConversationResumePostId(const BackendChannel& channel,
                                                const FollowingModel::Entry& entry,
                                                bool rootsOnly, bool requireCached = false,
                                                const QHash<QString, quint64>& readRoots = {})
{
    if (entry.resumeState != FollowingModel::ResumeState::FirstUnread
        || entry.firstUnreadPostId.isEmpty() || (rootsOnly && readRoots.contains(entry.firstUnreadPostId)))
        return {};
    const auto* post = channel.postIdToPost.value(entry.firstUnreadPostId, nullptr);
    if ((requireCached && !post)
        || !isConversationTargetCompatible(rootsOnly, post != nullptr,
                                           post ? post->root_id : QString()))
        return {};
    return entry.firstUnreadPostId;
}

class Account;
class Backend;
void openFollowingThread(Account& owner, const FollowingModel::Entry& entry);

// Selection/visibility is a frontend policy; cursor validation, root-only
// handling, transport fencing and actual navigation are shared.
void openFollowingConversation(Account& owner, Backend* session,
                               const FollowingModel::Entry& entry, bool fromFollowing,
                               const QString& currentChannelId,
                               std::function<bool()> stillSelected);

} // namespace Mattermost
