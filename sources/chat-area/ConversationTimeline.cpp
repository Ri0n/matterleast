// Shared conversation orchestration, extracted from ChatArea/ChatLogWidget.
#include "ConversationTimeline.h"

#include <QLoggingCategory>
#include <QPointer>

#include "ChannelPostSource.h"
#include "FilteredPostSource.h"
#include "OutboxPostSource.h"
#include "PostFilterPolicy.h"
#include "ThreadPostSource.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/PendingPostService.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/ThreadFollowService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"

namespace Mattermost::ConversationTimeline {
namespace {
Q_LOGGING_CATEGORY(lcReadDecision, "mattermost.timeline.trace", QtWarningMsg)
}

OutboxPostSource* create(PostRepository& repository, PendingPostService& outbox,
                         BackendChannel& channel, const QString& rootId, QObject& owner)
{
    AbstractPostSource* serverSource = nullptr;
    PendingPostService::VisibilityPredicate visible = [](const BackendPost&) { return true; };
    if (!rootId.isEmpty()) {
        serverSource = new ThreadPostSource(repository, channel, rootId, &owner);
    } else {
        const Storage* store = &channel.storage;
        visible = [store](const BackendPost& post) {
            const BackendUser* self = store->loginUser;
            return shouldShowMainTimelinePost(post.type, post.props.toObject(),
                                              self ? self->username : QString());
        };
        auto* raw = new ChannelPostSource(repository, channel, &owner);
        serverSource = new FilteredPostSource(*raw, visible, &owner);
        raw->setParent(serverSource);
    }
    // Delivery and the timeline use the same visibility policy.
    outbox.setVisibilityPredicate(channel.id, rootId, visible);
    auto* source = new OutboxPostSource(*serverSource, outbox, channel.id, rootId, &owner);
    serverSource->setParent(source);
    return source;
}

Attachment attach(Account& account, BackendChannel& channel,
                  const QString& rootId, QObject& owner)
{
    if (account.storage() != &channel.storage)
        return {};
    for (auto* retained : channel.findChildren<OutboxPostSource*>(
             QString(), Qt::FindDirectChildrenOnly)) {
        if (retained->rootPostId() == rootId) {
            QObject::disconnect(&account, &Account::openTimelinesChanged, retained, nullptr);
            retained->setParent(&owner);
            return {retained, true};
        }
    }
    return {create(account.posts(), account.outbox(), channel, rootId, owner), false};
}

void retain(Account& account, BackendChannel& channel, AbstractPostSource& source,
            QObject& owner, const QString& rootId)
{
    if (account.storage() != &channel.storage || source.parent() != &owner
        || !account.hasOpenTimeline(channel.id, rootId))
        return;
    source.setParent(&channel);
    const QPointer<Account> accountGuard(&account);
    const QPointer<BackendChannel> channelGuard(&channel);
    const QPointer<AbstractPostSource> sourceGuard(&source);
    QObject::connect(&account, &Account::openTimelinesChanged, &source,
        [accountGuard, channelGuard, sourceGuard, rootId] {
            if (accountGuard && channelGuard && sourceGuard
                && sourceGuard->parent() == channelGuard.data()
                && !accountGuard->hasOpenTimeline(channelGuard->id, rootId))
                delete sourceGuard.data();
        }, Qt::QueuedConnection);
}

void recover(AbstractPostSource& source)
{
    auto* authoritative = source.authoritativeSource();
    if (auto* thread = qobject_cast<ThreadPostSource*>(authoritative))
        thread->resyncAfterReconnect();
    else if (auto* channel = qobject_cast<ChannelPostSource*>(authoritative))
        channel->resyncAfterReconnect();
}

void observeReadThrough(FollowingModel& following, ConversationsManager& conversations,
                        BackendChannel& channel, const QString& rootId,
                        const BackendPost& post, bool sourceTailRead,
                        bool positionAuthoritative)
{
    const bool rootUnreadConversation = conversations.usesRootUnreadCounts(channel);
    const bool direct = channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel;
    if (!rootId.isEmpty()) {
        const bool threadAtEnd = sourceTailRead && positionAuthoritative;
        const auto* entry = following.findEntry(channel.id, rootId);
        const bool shouldAcknowledge = threadAtEnd && entry
            && (entry->requiresAttention()
                || entry->resumeState == FollowingModel::ResumeState::FirstUnread);
        const QString teamId = entry ? entry->teamId : QString();

        following.observeReadThrough(channel.id, rootId, post, threadAtEnd);
        if (shouldAcknowledge && !teamId.isEmpty()) {
            const auto* current = following.findEntry(channel.id, rootId);
            if (current && current->resumeState == FollowingModel::ResumeState::AtEnd)
                following.markThreadRead(teamId, rootId);
        }

        // CRT replies belong to a separate unread domain.
        if (direct && !rootUnreadConversation) {
            const bool channelAtEnd = threadAtEnd
                && (channel.last_post_at == 0 || post.create_at >= channel.last_post_at);
            following.observeReadThrough(channel.id, QString(), post, channelAtEnd);
            if (channelAtEnd)
                conversations.acknowledgeChannelRead(channel);
        }
        return;
    }

    bool channelAtEnd = sourceTailRead;
    if (direct) {
        const auto tail = rootUnreadConversation ? channel.last_root_post_at : channel.last_post_at;
        channelAtEnd = channelAtEnd && (tail == 0 || post.create_at >= tail);
    }
    const bool unreadBefore = conversations.isChannelUnread(channel);
    const bool mentionedBefore = conversations.hasUnreadMention(channel.id);
    following.observeReadThrough(channel.id, QString(), post, channelAtEnd, rootUnreadConversation);
    if (channelAtEnd)
        conversations.acknowledgeChannelRead(channel);

    const auto* remaining = following.findEntry(channel.id);
    qCDebug(lcReadDecision).nospace()
        << "READ_CHANNEL_DECISION channel=" << channel.id
        << " sourceTailRead=" << sourceTailRead
        << " rootUnreadCounts=" << rootUnreadConversation
        << " readPostAt=" << post.create_at
        << " lastRootPostAt=" << channel.last_root_post_at
        << " lastPostAt=" << channel.last_post_at
        << " channelAtEnd=" << channelAtEnd
        << " unreadBefore=" << unreadBefore
        << " mentionedBefore=" << mentionedBefore
        << " unreadAfter=" << conversations.isChannelUnread(channel)
        << " mentionedAfter=" << conversations.hasUnreadMention(channel.id)
        << " modelAttentionAfter=" << (remaining && remaining->requiresAttention())
        << " modelResumeState=" << (remaining ? static_cast<int>(remaining->resumeState) : -1)
        << " modelFirstUnread=" << (remaining ? remaining->firstUnreadPostId : QString());
}

bool checkpoint(Backend& backend, BackendChannel& channel, const QString& rootId,
                AbstractPostSource& source, int index, quint64 timestamp,
                const std::function<void(bool)>& completed)
{
    if (index < 0 || !source.isAuthoritativeRow(index)
        || index >= source.authoritativeItemCount() - 1)
        return false;
    if (!rootId.isEmpty()) {
        const auto* entry = FollowingModel::instance(backend).findEntry(channel.id, rootId);
        if (!entry || entry->teamId.isEmpty() || entry->lastViewedAt >= timestamp)
            return false;
        ThreadFollowService::instance(backend).markThreadReadThrough(
            entry->teamId, rootId, timestamp, completed);
        return true;
    }

    auto& conversations = ConversationsManager::instance(backend);
    if (conversations.channelLastViewedTime(channel.id) >= timestamp)
        return false;
    const int nextIndex = index + 1;
    const auto* next = source.postAt(nextIndex);
    if (!next || next->id.isEmpty() || !source.isAuthoritativeRow(nextIndex))
        return false; // Never guess a checkpoint in a sparse timeline.
    conversations.checkpointChannelRead(channel.id, next->id, completed);
    return true;
}

void markUnread(Backend& backend, BackendChannel& channel, const QString& rootId,
                const QString& postId, const QString& teamContextId,
                const std::function<void(bool)>& completed)
{
    if (rootId.isEmpty()) {
        ConversationsManager::instance(backend).markPostUnread(postId, completed);
        return;
    }
    QString teamId;
    if (const auto* entry = FollowingModel::instance(backend).findEntry(channel.id, rootId))
        teamId = entry->teamId;
    if (teamId.isEmpty() && channel.team)
        teamId = channel.team->id;
    if (teamId.isEmpty())
        teamId = teamContextId;
    ThreadFollowService::instance(backend).markThreadUnread(teamId, rootId, postId, completed);
}

} // namespace Mattermost::ConversationTimeline
