// SPDX-License-Identifier: MIT
#include "TimelineReadBinding.h"
#include "TimelineModel.h"
#include "backend/Account.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {
TimelineReadBinding::TimelineReadBinding()
{
    timer.setSingleShot(true);
    timer.setInterval(1000);
    connect(&timer, &QTimer::timeout, this, &TimelineReadBinding::checkpoint);
}

void TimelineReadBinding::reset()
{
    timer.stop();
    ++epoch;
    sentAt = 0;
    inFlight = false;
}

void TimelineReadBinding::clear()
{
    reset();
    connections.reset();
    model.clear();
    parentModel.clear();
    source.clear();
    channel.clear();
    account.clear();
    active = {};
}

bool TimelineReadBinding::enabled() const
{
    return account && channel && model && source && model->source() == source.data() && active();
}

void TimelineReadBinding::bind(Account& owner, BackendChannel& room, TimelineModel& timeline,
                               const QString& rootId, std::function<bool()> visible, TimelineModel* retainedParent)
{
    clear();
    account = &owner;
    channel = &room;
    model = &timeline;
    parentModel = retainedParent;
    root = rootId;
    active = std::move(visible);
    source = timeline.source();
    timeline.setThreadRootId(root);
    connections = std::make_unique<QObject>();
    auto* context = connections.get();
    connect(&timeline, &TimelineModel::visibleRootObserved, context, [this](const QString& id) {
        if (!enabled() || root.isEmpty() || id != root) return;
        const int i = source->indexOfPost(id);
        const auto* post = i >= 0 && source->isAuthoritativeRow(i) ? source->postAt(i) : nullptr;
        if (post && post->id == id && post->channel_id == channel->id && source->isPostPositionAuthoritative(id))
            account->conversations().observeThreadRoot(*channel, *post);
    });
    connect(&timeline, &TimelineModel::visiblePostObserved, context, [this](const QString& id, bool tail) {
        if (!enabled()) return;
        const int i = source->indexOfPost(id);
        if (i < 0 || !source->isAuthoritativeRow(i) || !source->isPostPositionAuthoritative(id)) return;
        const auto* post = source->postAt(i);
        if (!post || post->id != id || post->channel_id != channel->id) return;
        const QPointer<QObject> guard(connections.get());
        account->following().observeVisiblePost(account->conversations(), *channel, root, *post,
            tail && i == source->authoritativeItemCount() - 1, true);
        if (!guard || !model) return;
        if (tail) timer.stop();
        else if (!inFlight && model->unreadCount()) timer.start();
    });
    auto& conversations = owner.conversations();
    connect(&conversations, &ConversationsManager::channelActivityChanged, context,
        [this](const QString& id) { if (channel && id == channel->id) refresh(); });
    connect(&conversations, &ConversationsManager::channelActivityReset, context, [this] { refresh(); });
    connect(&owner.following(), &FollowingModel::changed, context,
        [this](const QString& id) { if (id.isEmpty() || (channel && channel->id == id)) refresh(); });
    connect(&conversations, &ConversationsManager::channelUnreadRewound, context,
        [this](const QString& id, const QString& postId) {
            auto* target = root.isEmpty() ? model.data() : parentModel.data();
            if (!channel || channel->id != id || !target || !target->source()) return;
            if (root.isEmpty()) reset();
            target->resetReadObservation(postId);
            refresh();
        });
    refresh();
}

void TimelineReadBinding::refresh()
{
    if (!account || !channel) return;
    const auto update = [this](TimelineModel* target, const QString& thread) {
        if (!target || !target->source()) return;
        const auto* entry = account->following().findEntry(channel->id, thread);
        const auto count = thread.isEmpty() ? account->conversations().channelUnreadSpan(*channel, true)
                                            : quint64(entry ? qMax(0, entry->unreadReplies) : 0);
        target->setUnreadState(count, entry ? entry->firstUnreadPostId : QString(),
            entry && entry->hasLocalProgress() ? entry->readThroughPostId : QString(),
            thread.isEmpty() ? account->conversations().readRoots(channel->id) : QHash<QString, quint64>{});
    };
    update(parentModel.data(), {});
    update(model.data(), root);
}

void TimelineReadBinding::resume()
{
    if (enabled() && !inFlight && model->unreadCount() && model->readCheckpoint(root.isEmpty()).timestamp > sentAt)
        timer.start();
}

void TimelineReadBinding::checkpoint()
{
    if (!enabled() || inFlight || !model->unreadCount()) return;
    const auto point = model->readCheckpoint(root.isEmpty());
    if (!point.timestamp || point.timestamp <= sentAt) return;
    const auto generation = ++epoch;
    inFlight = true;
    const QPointer<TimelineReadBinding> guard(this);
    const bool started = account->following().checkpointReadThrough(
        account->conversations(), channel->id, root, point.timestamp, point.nextPostId,
        [guard, generation, timestamp = point.timestamp](bool success) {
            if (!guard || guard->epoch != generation || !guard->inFlight) return;
            guard->inFlight = false;
            if (!success || !guard->enabled()) return;
            guard->sentAt = timestamp;
            guard->account->following().reconcileReadCheckpoint(guard->account->conversations(),
                *guard->channel, guard->root, guard->model->observedAuthoritativeTailAt());
            if (!guard || guard->epoch != generation) return;
            guard->refresh();
            if (guard && guard->epoch == generation) guard->resume();
        });
    if (!started && guard && epoch == generation) inFlight = false;
}
} // namespace Mattermost
