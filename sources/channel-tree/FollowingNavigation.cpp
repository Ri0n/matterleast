#include "FollowingNavigation.h"

#include <QPointer>
#include <QLoggingCategory>
#include <utility>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "navigation/AppNavigationService.h"

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(lcActivityNavigation, "mattermost.timeline.activity", QtWarningMsg)
}

// Opening a followed thread is navigation only. Read acknowledgement comes
// from viewport visibility, including the lower-edge rule for tall messages.
void openFollowingThread(Account& owner, const FollowingModel::Entry& entry)
{
    if (entry.threadId.isEmpty() || entry.channelId.isEmpty())
        return;
    qCDebug(lcActivityNavigation) << "ACTIVITY_OPEN" << "thread=" << !entry.synthetic
        << "synthetic=" << entry.synthetic << "unreadReplies=" << entry.unreadReplies
        << "unreadMentions=" << entry.unreadMentions;
    if (entry.synthetic) {
        const QString postId = entry.threadId;
        owner.following().ensureThreadsFresh();
        owner.navigation().openConversationPost(postId);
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
        entry ? entry->readThroughPostId : QString());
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

    qCDebug(lcActivityNavigation) << "ACTIVITY_OPEN" << "thread=" << false
        << "synthetic=" << false << "fromFollowing=" << fromFollowing;
    const bool rootsOnly = owner.conversations().usesRootUnreadCounts(*channel);
    if (fromFollowing || !session) {
        const auto target = followingConversationResumePostId(
            *channel, entry, rootsOnly, !session);
        if (!target.isEmpty()) {
            owner.navigation().openConversationPost(target);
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
            owner.navigation().openConversationPost(target);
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
         stillSelected = std::move(stillSelected)](const QString& postId) {
            if (!accountGuard || !sessionGuard || !channelGuard
                || accountGuard->backend() != sessionGuard.data()
                || !accountGuard->navigation().isNavigationCurrent(request)
                || !stillSelected || !stillSelected())
                return;

            auto& owner = *accountGuard;
            const auto* channel = owner.storage()->getChannelById(channelId);
            if (channel != channelGuard.data())
                return;
            const auto* entry = fromFollowing ? owner.following().findEntry(channelId) : nullptr;
            if (fromFollowing && (!entry || entry->resumeState == FollowingModel::ResumeState::AtEnd)) {
                owner.navigation().openChannel(channelId);
                return;
            }
            const bool currentRootsOnly = owner.conversations().usesRootUnreadCounts(*channel);
            if (entry) {
                const auto target = followingConversationResumePostId(*channel, *entry, currentRootsOnly);
                if (!target.isEmpty()) {
                    owner.navigation().openConversationPost(target);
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
            if (!postId.isEmpty() && compatible
                && (!entry || !isStaleConversationResumeTarget(*entry, *channel, postId))) {
                owner.navigation().openConversationPost(postId);
                return;
            }

            const QString target = currentRootsOnly ? cachedUnreadRoot(owner, *channel, entry) : QString();
            if (!target.isEmpty())
                owner.navigation().openConversationPost(target);
            else
                owner.navigation().openChannel(channelId);
        }, rootsOnly);
}

} // namespace Mattermost
