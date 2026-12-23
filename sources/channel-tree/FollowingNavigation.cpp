#include "FollowingNavigation.h"

#include <QPointer>
#include <utility>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "navigation/AppNavigationService.h"

namespace Mattermost {

// Opening a followed thread is navigation only. Read acknowledgement comes
// from viewport visibility, including the lower-edge rule for tall messages.
void openFollowingThread(Account& owner, const FollowingModel::Entry& entry)
{
    if (entry.threadId.isEmpty() || entry.channelId.isEmpty())
        return;
    // An explicit local rewind takes precedence over a stale server cursor.
    // Copy the ID before navigation can invalidate the selected entry.
    const auto marked = owner.following().manualUnreadPostId(entry.channelId, entry.threadId);
    if (!marked.isEmpty() && marked != entry.threadId && owner.backend()) {
        owner.navigation().openPost(marked);
        return;
    }
    if (entry.synthetic) {
        const QString postId = entry.threadId;
        owner.following().ensureThreadsFresh();
        owner.navigation().openPost(postId);
        return;
    }

    if (!owner.backend()) {
        const auto* channel = owner.storage()->getChannelById(entry.channelId);
        if (channel && channel->postIdToPost.contains(entry.firstUnreadPostId))
            owner.navigation().openPost(entry.firstUnreadPostId);
        else
            owner.navigation().openThread(entry.channelId, entry.threadId);
        return;
    }

    if (entry.resumeState == FollowingModel::ResumeState::AtEnd) {
        owner.navigation().openThread(entry.channelId, entry.threadId);
        return;
    }

    const uint64_t resumeAfter = entry.hasLocalProgress()
        ? entry.readThroughCreateAt : entry.lastViewedAt;
    const QString fallback = entry.resumeState == FollowingModel::ResumeState::FirstUnread
        ? entry.firstUnreadPostId : QString();
    owner.navigation().openThreadAtLastViewed(entry.channelId, entry.threadId,
                                              resumeAfter, fallback, {}, false);
}

namespace {

QString cachedUnreadRoot(Account& owner, const BackendChannel& channel,
                         const FollowingModel::Entry* entry)
{
    return firstCachedUnreadRootPostId(channel,
        owner.conversations().channelLastViewedTime(channel.id),
        entry ? entry->readThroughCreateAt : 0,
        entry ? entry->readThroughPostId : QString(),
        owner.conversations().readRoots(channel.id));
}

} // namespace

void openFollowingConversation(Account& owner, Backend* session,
                               const FollowingModel::Entry& entry, bool fromFollowing,
                               const QString& currentChannelId,
                               std::function<bool()> stillSelected)
{
    if (entry.isThread() || entry.channelId.isEmpty())
        return;
    const QString channelId = entry.channelId;
    auto* channel = owner.storage()->getChannelById(channelId);
    if (!channel)
        return;
    if (session && owner.backend() != session)
        session = nullptr;

    const bool rootsOnly = owner.conversations().usesRootUnreadCounts(*channel);
    const auto readRoots = owner.conversations().readRoots(channelId);
    if (fromFollowing || !session) {
        const auto target = followingConversationResumePostId(
            *channel, entry, rootsOnly, !session, readRoots);
        if (!target.isEmpty()) {
            owner.navigation().openUnreadConversationPost(target);
            return;
        }
    }
    // A sparse cache cannot prove that its oldest unread root is the
    // first unread root in the channel. Online, resolve the server cursor
    // before considering the cached fallback. Offline the cache is all we have.
    if (rootsOnly && !session) {
        const auto target = cachedUnreadRoot(owner, *channel,
            fromFollowing ? &entry : nullptr);
        if (!target.isEmpty()) {
            owner.navigation().openUnreadConversationPost(target);
            return;
        }
    }
    if (!session || (fromFollowing &&
            (entry.resumeState == FollowingModel::ResumeState::AtEnd
             || (currentChannelId == channelId && !entry.requiresAttention())))) {
        owner.navigation().openChannel(channelId);
        return;
    }

    const QPointer<Account> accountGuard(&owner);
    const QPointer<Backend> sessionGuard(session);
    const QPointer<BackendChannel> channelGuard(channel);
    const auto request = owner.navigation().beginNavigation();
    if (!accountGuard || !sessionGuard || !channelGuard
        || accountGuard->backend() != sessionGuard.data()
        || accountGuard->storage()->getChannelById(channelId) != channelGuard.data()
        || !accountGuard->navigation().isNavigationCurrent(request))
        return;
    sessionGuard->retrieveChannelUnreadPost(*channelGuard,
        [accountGuard, sessionGuard, channelGuard, channelId, fromFollowing, rootsOnly, request,
         ingestTarget = owner.posts().prepareUnreadPostIngest(*channelGuard),
         stillSelected = std::move(stillSelected)](const QString& postId, const QJsonObject& post) {
            const auto isCurrent = [&] {
                return accountGuard && sessionGuard && channelGuard
                    && accountGuard->backend() == sessionGuard.data()
                    && accountGuard->navigation().isNavigationCurrent(request)
                    && accountGuard->storage()->getChannelById(channelId) == channelGuard.data()
                    && stillSelected && stillSelected();
            };
            if (!isCurrent())
                return;

            auto& owner = *accountGuard;
            const auto* channel = channelGuard.data();
            const auto* entry = fromFollowing ? owner.following().findEntry(channelId) : nullptr;
            if (fromFollowing && (!entry || entry->resumeState == FollowingModel::ResumeState::AtEnd)) {
                owner.navigation().openChannel(channelId);
                return;
            }
            const bool currentRootsOnly = owner.conversations().usesRootUnreadCounts(*channel);
            const auto currentReads = owner.conversations().readRoots(channelId);
            if (entry) {
                const auto target = followingConversationResumePostId(*channel, *entry, currentRootsOnly,
                                                                       false, currentReads);
                if (!target.isEmpty()) {
                    owner.navigation().openUnreadConversationPost(target);
                    return;
                }
            }

            // A legacy request may have been in flight when CRT became active.
            // Only accept a verified root in that case; a root-only server
            // response was already checked by Backend.
            const auto* cached = channel->postIdToPost.value(postId, nullptr);
            const bool compatible = rootsOnly
                || isConversationTargetCompatible(currentRootsOnly, cached != nullptr,
                                                   cached ? cached->root_id : QString());
            std::uint64_t createAt = cached ? cached->create_at : 0;
            if (!cached && post.value(QStringLiteral("id")).toString() == postId
                && post.value(QStringLiteral("channel_id")).toString() == channelId)
                createAt = post.value(QStringLiteral("create_at")).toVariant().toULongLong();
            if (!postId.isEmpty() && compatible && !currentReads.contains(postId)
                && !isStaleChannelUnreadTarget(owner.conversations().channelLastViewedTime(channelId),
                                               createAt, entry, postId)) {
                // Keep discarded navigation responses out of both caches. Ingest
                // can publish body/metadata changes and trigger a new selection.
                const bool targetAlreadyFetched = ingestTarget(postId, post);
                if (isCurrent())
                    owner.navigation().openUnreadConversationPost(postId, targetAlreadyFetched);
                return;
            }

            // The bounded window can contain only individually read roots.
            // A sparse cached tail cannot establish the next unread position.
            if (currentRootsOnly && !currentReads.isEmpty()) {
                auto first = currentReads.cbegin();
                for (auto it = first; it != currentReads.cend(); ++it)
                    if (it.value() < first.value() || (it.value() == first.value() && it.key() < first.key()))
                        first = it;
                owner.navigation().openThreadRootInChannel(channelId, first.key(), false);
                return;
            }
            const QString target = currentRootsOnly ? cachedUnreadRoot(owner, *channel, entry) : QString();
            if (!target.isEmpty())
                owner.navigation().openUnreadConversationPost(target);
            else
                owner.navigation().openChannel(channelId);
        }, rootsOnly, [accountGuard, channelId] {
            return accountGuard ? accountGuard->conversations().readRoots(channelId)
                                : ChannelActivityTracker::ReadRoots{};
        });
}

} // namespace Mattermost
