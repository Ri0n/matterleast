#include "FollowingModel.h"

#include <algorithm>
#include <limits>
#include <utility>

#include <QDateTime>
#include <QLoggingCategory>
#include <QPointer>
#include <QStringView>

#include "Backend.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include "ConversationsManager.h"
#include "Storage.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"
#include "types/BackendTeam.h"

namespace Mattermost {
namespace {

Q_LOGGING_CATEGORY(lcReadDecision, "mattermost.timeline.trace", QtWarningMsg)

constexpr int ThreadRefreshDelayMs = 300;

uint64_t nowMs()
{
    return static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch());
}

QString manualUnreadKey(const QString& channelId, const QString& threadId)
{
    return threadId.isEmpty()
        ? QStringLiteral("c:") + channelId
        : QStringLiteral("t:") + channelId + QLatin1Char(':') + threadId;
}

} // namespace

FollowingModel::FollowingModel(Storage& storage, ConversationsManager& conversations, QObject* parent)
    : QObject(parent), storage_(storage), conversations_(conversations)
{
    autoUnfollowTimer_.setSingleShot(true);
    connect(&autoUnfollowTimer_, &QTimer::timeout, this, &FollowingModel::scanInactiveThreads);
    connect(MLOptions::instance()->optionObject<int>(THREAD_AUTO_UNFOLLOW_DAYS, 0),
            &MLOptionObject::changed, this, &FollowingModel::scheduleAutoUnfollow);
    threadRefreshTimer_.setSingleShot(true);
    threadRefreshTimer_.setInterval(ThreadRefreshDelayMs);
    connect(&threadRefreshTimer_, &QTimer::timeout,
            this, &FollowingModel::refreshThreads);
}

void FollowingModel::setBackend(Backend* backend)
{
    if (backend_ == backend || (backend && &backend->getStorage() != &storage_))
        return;
    if (backend_)
        detachBackend(*backend_);
    if (!backend)
        return;
    backend_ = backend;
    sessionConnections_ = new QObject(this);
    auto* context = sessionConnections_.data();
    connect(backend, &Backend::sessionEnding, context,
            [this, backend] { detachBackend(*backend); });
    connect(backend, &Backend::onNewPost, context,
            [this](BackendChannel& channel, const BackendPost& post) {
        // ConversationsManager publishes the channel counters separately.
        if (noteIncomingPost(channel, post))
            emit changed(channel.id);

        if (!post.root_id.isEmpty() || post.currentUserMentioned) {
            scheduleThreadRefresh();
        }
    });

    connect(backend, &Backend::onChannelViewed, context,
            [this](const BackendChannel& channel) {
        channelViewed(channel.id, std::numeric_limits<quint64>::max());
    });
    connect(&conversations_, &ConversationsManager::explicitChannelReadAcknowledged,
            context, [this](const QString& id, quint64 viewedAt) { channelViewed(id, viewedAt); });

    connect(backend, &Backend::onWebSocketConnect, context,
            [this] { scheduleThreadRefresh(); });
    connect(backend, &Backend::onAllTeamChannelsPopulated, context,
            [this] { reconcileCatalog(); });
    connect(backend, &Backend::onRealtimeRecovered, context,
            [this] {
                if (tree_) {
                    resetPages();
                    tree_->failed = false;
                    tree_->newFollows.clear();
                    tree_->resolving.clear();
                    tree_->cursor.reset();
                    tree_->coveredSince.clear();
                    for (auto it = tree_->history.cbegin(); it != tree_->history.cend(); ++it)
                        tree_->stale.insert(it.key());
                    recentCursor_.reset();
                }
                noteThreadUpdated();
            });
    connect(backend, &Backend::serverThreadStateChanged, context,
            [this] { noteThreadUpdated(); });

    auto& sidebar = conversations_;
    const auto update = [this](const QString& id) {
        if (syncConversation(id))
            emit changed(id);
    };
    connect(&sidebar, &ConversationsManager::channelActivityChanged, context, update);
    connect(&sidebar, &ConversationsManager::channelMutedChanged, context, update);
    connect(&sidebar, &ConversationsManager::channelActivityReset, context, [this] {
        syncConversations();
        emit changed({});
    });

    auto& followService = ThreadFollowService::instance(*backend_);
    connect(&followService, &ThreadFollowService::subscriptionChanged, context,
            [this](const QString& id, bool following) {
        if (tree_ && !following) {
            tree_->newFollows.remove(id);
            tree_->resolving.remove(id);
        } else if (tree_ && tree_->since && !tree_->history.contains(id)) {
            tree_->newFollows.insert(id, QString());
        }
        if (subscriptionKey_.isEmpty())
            return;
        if (scanning_)
            changedDuringScan_.insert(id);
        if (following) {
            subscriptionActivity_.insert(id, qint64(nowMs()));
            saveSubscriptionActivity();
        } else if (subscriptionActivity_.remove(id) && !scanning_) {
            saveSubscriptionActivity();
        }
    });
    // This signal covers accepted local posts and posts sent from another client.
    connect(backend, &Backend::serverPostBodyObserved, context, [this](const QJsonObject& post) {
        if (subscriptionKey_.isEmpty() || !storage_.loginUser
            || post.value("user_id").toString() != storage_.loginUser->id)
            return;
        const auto id = post.value("root_id").toString();
        const auto created = post.value("create_at").toVariant().toLongLong();
        if (id.isEmpty() || created <= subscriptionActivity_.value(id).toLongLong())
            return;
        if (scanning_)
            changedDuringScan_.insert(id);
        if (subscriptionActivity_.contains(id)) {
            subscriptionActivity_.insert(id, created);
            saveSubscriptionActivity();
        }
    });
    if (tree_) connectThreadTree();
    connect(&followService, &ThreadFollowService::followingChanged, context,
            [this](const QString& team, const QString& threadId, bool following) {
        if (tree_ && tree_->newFollows.contains(threadId)) tree_->newFollows[threadId] = team;
        if (scanning_ && !following)
            changedDuringScan_.insert(threadId);
        if (!following) {
            if (tree_) {
                if (tree_->pending) tree_->pending->ignored.insert(threadId);
                if (pendingPage_) pendingPage_->ignored.insert(threadId);
                forgetTreeRow(threadId);
            } else {
                pendingPage_.reset();
            }
            if (olderThreads_.remove(threadId))
                emit changed({});
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->isThread() && it->threadId == threadId) {
                    const auto id = it->channelId;
                    if (!manualAttentionKeys_.contains(manualUnreadKey(id, threadId))) {
                        entries_.erase(it);
                        rebuildThreadIndex();
                    }
                    emit changed(id);
                    break;
                }
            }
        }
        // Multiple successful removals only need one trailing refresh.
        if (scanning_ && !following && threadRefreshTimer_.isActive())
            threadRefreshTimer_.start();
        scheduleThreadRefresh();
    });

    // Local snapshots need no membership request. Authenticated sessions
    // keep their previous projection until the new catalog is loaded.
    if (!backend->loggedIn() || backend->accountCatalogReady())
        reconcileCatalog();
}

void FollowingModel::setThreadTreeEnabled(bool enabled)
{
    if (enabled == bool(tree_)) return;
    if (!enabled) {
        tree_.reset();
        pages_.clear();
        // A shared request may still have a live Activity waiter.
        if (!pendingPage_) reads_.clear();
        return;
    }
    tree_ = std::make_unique<ThreadTree>();
    rebuildThreadIndex();
    if (backend_) connectThreadTree();
}

void FollowingModel::connectThreadTree()
{
    auto* backend = backend_.data();
    auto* context = &tree_->events;
    connect(backend, &Backend::serverRootDeleted, context, [this](const QString& id) {
        tree_->newFollows.remove(id);
        tree_->resolving.remove(id);
        if (tree_->pending) tree_->pending->ignored.insert(id);
        if (pendingPage_) pendingPage_->ignored.insert(id);
        // A snapshot started before the deletion must not resurrect the root.
        // No new refresh is needed, even if the tree is hidden immediately.
        if (threadRefreshInFlight_) threadRefreshInFlight_->ignored.insert(id);
        const auto historyChannel = takeTreeRow(id);
        const bool older = olderThreads_.remove(id);
        const int index = tree_->byId.value(id, -1);
        const auto channel = index < 0 ? QString() : entries_.at(index).channelId;
        if (index >= 0) {
            entries_.removeAt(index);
            rebuildThreadIndex();
        }
        if (index >= 0 || older) emit changed(channel.isEmpty() ? historyChannel : channel);
        else if (!historyChannel.isEmpty()) emit treeHistoryChanged({historyChannel}, false);
    });
    connect(backend, &Backend::serverPostEdited, context,
            [this](const QString& channel, const QJsonObject& post) {
        const auto id = post.value("id").toString();
        auto* row = findThreadMutable(id);
        auto older = olderThreads_.find(id);
        auto history = tree_->history.find(id);
        if (!row && older == olderThreads_.end() && history == tree_->history.end()) return;
        const auto message = post.value("message").toString();
        const bool attachment = message.trimmed().isEmpty() && ThreadFollowService::hasAttachment(post);
        const auto update = [&](auto& entry) {
            entry.message = message;
            entry.hasAttachment = attachment;
        };
        if (row) update(*row);
        if (older != olderThreads_.end()) update(*older);
        if (history != tree_->history.end()) update(*history);
        if (row || older != olderThreads_.end()) emit changed(channel);
        else emit treeHistoryChanged({channel}, false);
    });
}

void FollowingModel::detachBackend(Backend& backend)
{
    if (backend_ != &backend)
        return;
    ++sessionGeneration_;
    resetPages();
    if (tree_) {
        tree_ = std::make_unique<ThreadTree>();
        rebuildThreadIndex();
    }
    clearOlderThreads();
    recentCursor_.reset();
    backend_.clear();
    delete sessionConnections_.data();
    threadRefreshTimer_.stop();
    threadRefreshInFlight_.reset();
    threadRefreshRequested_ = false;
    threadSnapshotDirty_ = true;
    catalogReady_ = false;
    scheduleAutoUnfollow();
}

void FollowingModel::clear()
{
    const auto removed = threadChannels(true);
    if (backend_)
        detachBackend(*backend_);
    manualUnreadMarkers_.clear();
    personalMentionTimes_.clear();
    manualAttentionKeys_.clear();
    entries_.clear();
    rebuildThreadIndex();
    initialized_ = false;
    if (!removed.isEmpty()) emit treeHistoryChanged(removed, false);
    emit changed({});
}

void FollowingModel::reconcileCatalog()
{
    if (!backend_)
        return;
    const QPointer<FollowingModel> guard(this);
    const auto generation = sessionGeneration_;
    const auto apply = [guard, generation] {
        if (!guard || !guard->backend_ || guard->sessionGeneration_ != generation)
            return;
        guard->catalogReady_ = true;
        if (!guard->autoUnfollowTimer_.isActive() && !guard->scanning_)
            guard->scheduleAutoUnfollow();
        guard->syncConversations();
        // Scan cached mention flags once, not on every reconnect: otherwise
        // already acknowledged synthetic mentions could be resurrected.
        if (!guard->initialized_) {
            guard->initialized_ = true;
            guard->seedCachedMentions();
        }
        emit guard->changed({});
        guard->scheduleThreadRefresh();
    };
    if (!backend_->loggedIn())
        apply();
    else
        conversations_.retrieveChannelMemberships(apply);
}

void FollowingModel::saveSubscriptionActivity()
{
    MLOptions::instance()->setValue(subscriptionKey_, subscriptionActivity_);
}

void FollowingModel::scheduleAutoUnfollow()
{
    ++autoUnfollowGeneration_;
    autoUnfollowTimer_.stop();
    scanning_ = false;
    inactiveThreads_.clear();
    changedDuringScan_.clear();
    subscriptionActivity_.clear();
    subscriptionKey_.clear();
    auto* options = MLOptions::instance();
    const int days = options->value<int>(THREAD_AUTO_UNFOLLOW_DAYS, 0);
    if (!backend_ || !catalogReady_ || !storage_.loginUser || storage_.teams.empty()
        || days <= 0 || days > THREAD_AUTO_UNFOLLOW_MAX_DAYS)
        return;
    const auto account = backend_->networkSession().cachePartitionId(storage_.loginUser->id);
    if (account.isEmpty())
        return;
    subscriptionKey_ = QStringLiteral("threadSubscriptions/") + account;
    subscriptionActivity_ = options->value<QVariantMap>(subscriptionKey_);
    autoUnfollowTimer_.start(1000);
}

void FollowingModel::scanInactiveThreads()
{
    const auto days = MLOptions::instance()->value<int>(THREAD_AUTO_UNFOLLOW_DAYS, 0);
    if (!backend_ || !storage_.loginUser || days <= 0 || days > THREAD_AUTO_UNFOLLOW_MAX_DAYS)
        return;
    constexpr int day = 24 * 60 * 60 * 1000;
    const auto cutoff = QDateTime::currentMSecsSinceEpoch() - qint64(days) * day;
    if (cutoff <= 0)
        return;
    inactiveBefore_ = uint64_t(cutoff);
    scanning_ = true;
    ThreadFollowService::instance(*backend_).querySubscriptionHistory(
        [guard = QPointer<FollowingModel>(this), generation = autoUnfollowGeneration_](
            bool success, QVector<ThreadFollowService::ThreadSummary> rows) {
            if (!guard || guard->autoUnfollowGeneration_ != generation)
                return;
            if (!success) {
                guard->scanning_ = false;
                guard->changedDuringScan_.clear();
                guard->autoUnfollowTimer_.start(60 * 60 * 1000);
                return;
            }

            // An absent ID after the initial inventory is a new subscription.
            // Keep observed transitions that raced this paged snapshot.
            QSet<QString> present = guard->changedDuringScan_;
            for (const auto& row : std::as_const(rows))
                present.insert(row.id);
            auto& activity = guard->subscriptionActivity_;
            for (auto it = activity.begin(); it != activity.end();) {
                if (it.key() != "initialized" && !present.contains(it.key()))
                    it = activity.erase(it);
                else
                    ++it;
            }
            guard->inactiveThreads_ = std::move(rows);
            guard->checkNextSubscription(generation);
        });
}

bool FollowingModel::canUnfollow(const ThreadFollowService::ThreadSummary& thread) const
{
    return backend_ && !changedDuringScan_.contains(thread.id)
        && !ThreadFollowService::instance(*backend_).followUpdatePending(thread.id);
}

void FollowingModel::advanceSubscriptions(quint64 generation)
{
    if (generation == autoUnfollowGeneration_)
        QTimer::singleShot(150, this, [this, generation] { checkNextSubscription(generation); });
}

void FollowingModel::checkNextSubscription(quint64 generation)
{
    if (generation != autoUnfollowGeneration_ || !backend_)
        return;
    while (!inactiveThreads_.isEmpty()) {
        const auto thread = inactiveThreads_.takeLast();
        if (!canUnfollow(thread))
            continue;
        const auto anchor = subscriptionActivity_.value(thread.id).toULongLong();
        if (!subscriptionActivity_.contains(thread.id) && subscriptionActivity_.contains("initialized")) {
            subscriptionActivity_.insert(thread.id, qint64(nowMs()));
            continue;
        }
        if (anchor >= inactiveBefore_)
            continue;
        if (thread.ownRootAt >= inactiveBefore_) {
            subscriptionActivity_.insert(thread.id, qint64(thread.ownRootAt));
            continue;
        }
        if ((anchor || thread.ownRootAt) && thread.lastReplyAt < inactiveBefore_) {
            if (!anchor)
                subscriptionActivity_.insert(thread.id, qint64(thread.ownRootAt));
            verifySubscription(generation, thread);
            return;
        }

        if (!anchor)
            subscriptionActivity_.insert(thread.id, 0); // retry an incomplete initial history next pass
        // Mattermost does not expose follow time. Bootstrap existing threads
        // from the latest own post, then only look for missed recent replies.
        ThreadFollowService::instance(*backend_).queryLastOwnReply(thread, anchor ? inactiveBefore_ : 1,
            [guard = QPointer<FollowingModel>(this), generation, thread, anchor](std::optional<uint64_t> reply) {
                if (!guard || generation != guard->autoUnfollowGeneration_)
                    return;
                if (!guard->canUnfollow(thread) || !reply) {
                    guard->advanceSubscriptions(generation);
                    return;
                }
                const uint64_t own = std::max(thread.ownRootAt, *reply);
                const uint64_t last = std::max(uint64_t(anchor), own);
                guard->subscriptionActivity_.insert(thread.id, qint64(last ? last : nowMs()));
                if (last && last < guard->inactiveBefore_)
                    guard->verifySubscription(generation, thread);
                else
                    guard->advanceSubscriptions(generation);
            });
        return;
    }
    subscriptionActivity_.insert("initialized", true);
    saveSubscriptionActivity();
    scanning_ = false;
    changedDuringScan_.clear();
    autoUnfollowTimer_.start(24 * 60 * 60 * 1000);
}

void FollowingModel::verifySubscription(quint64 generation, const ThreadFollowService::ThreadSummary& thread)
{
    ThreadFollowService::instance(*backend_).queryThread(thread.teamId, thread.id,
        [guard = QPointer<FollowingModel>(this), generation, thread](const ThreadFollowService::ThreadState& state) {
            if (!guard || guard->autoUnfollowGeneration_ != generation)
                return;
            if (state.verifiedActivity != thread.lastReplyAt || !guard->canUnfollow(thread)) {
                guard->advanceSubscriptions(generation);
                return;
            }
            ThreadFollowService::instance(*guard->backend_).setFollowing(thread.teamId, thread.id, false,
                [guard, generation](bool) {
                    if (guard) guard->advanceSubscriptions(generation);
                });
        });
}

void FollowingModel::seedCachedMentions()
{
    // Recipient-specific mention flags can predate construction of the sidebar.
    for (auto it = storage_.channels.cbegin();
         it != storage_.channels.cend(); ++it) {
        BackendChannel* channel = it.value();
        if (!channel) {
            continue;
        }
        for (const auto& handle : channel->posts) {
            const BackendPost& post = *handle;
            noteMention(*channel, post);
        }
    }
}

const FollowingModel::Entry* FollowingModel::findEntry(const QString& channelId,
                                                        const QString& threadId) const
{
    if (tree_ && !threadId.isEmpty()) {
        const auto* row = findThread(threadId);
        return row && row->channelId == channelId ? row : nullptr;
    }
    for (const Entry& entry : entries_) {
        if (entry.channelId == channelId && entry.threadId == threadId) {
            return &entry;
        }
    }
    return nullptr;
}

FollowingModel::Entry* FollowingModel::findEntryMutable(const QString& channelId,
                                                         const QString& threadId)
{
    if (tree_ && !threadId.isEmpty()) {
        auto* row = findThreadMutable(threadId);
        return row && row->channelId == channelId ? row : nullptr;
    }
    for (Entry& entry : entries_) {
        if (entry.channelId == channelId && entry.threadId == threadId) {
            return &entry;
        }
    }
    return nullptr;
}

void FollowingModel::indexLastThread()
{
    if (!tree_) return;
    const auto& row = entries_.last();
    if (!row.isThread()) return;
    const int index = int(entries_.size()) - 1;
    tree_->byId.insert(row.threadId, index);
    tree_->byChannel[row.channelId].append(index);
}

void FollowingModel::rebuildThreadIndex()
{
    if (!tree_) return;
    tree_->byChannel.clear();
    tree_->byId.clear();
    for (int i = 0; i < entries_.size(); ++i) {
        const auto& row = entries_.at(i);
        if (!row.isThread()) continue;
        tree_->byId.insert(row.threadId, i);
        tree_->byChannel[row.channelId].append(i);
    }
}

int FollowingModel::threadIndex(const QString& threadId) const
{
    if (tree_) return tree_->byId.value(threadId, -1);
    const QStringView id(threadId);
    const auto it = std::find_if(entries_.cbegin(), entries_.cend(), [id](const Entry& row) {
        return row.isThread() && QStringView(row.threadId) == id;
    });
    return it == entries_.cend() ? -1 : int(it - entries_.cbegin());
}

const FollowingModel::Entry* FollowingModel::findThread(const QString& threadId) const
{
    const int index = threadIndex(threadId);
    return index < 0 ? nullptr : &entries_.at(index);
}

FollowingModel::Entry* FollowingModel::findThreadMutable(const QString& threadId)
{
    const int index = threadIndex(threadId);
    return index < 0 ? nullptr : &entries_[index];
}

void FollowingModel::syncConversations()
{
    if (!backend_ || !catalogReady_)
        return;
    // Only the initial catalog and an account-wide reset can invalidate every row.
    QVector<Entry> next;
    next.reserve(entries_.size());
    QHash<QString, const Entry*> previous;
    for (const auto& entry : std::as_const(entries_)) {
        if (entry.isThread())
            next.push_back(entry);
        else
            previous.insert(entry.channelId, &entry);
    }
    for (const auto* channel : std::as_const(storage_.channels)) {
        if (!channel)
            continue;
        const auto* old = previous.value(channel->id);
        Entry entry = old ? *old : Entry{};
        if (projectConversation(*channel, entry))
            next.push_back(std::move(entry));
    }
    entries_ = std::move(next);
    rebuildThreadIndex();
}

bool FollowingModel::syncConversation(const QString& channelId)
{
    if (!backend_ || !catalogReady_ || channelId.isEmpty())
        return false;
    const auto* channel = storage_.getChannelById(channelId);
    auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& row) {
        return !row.isThread() && row.channelId == channelId;
    });
    Entry next = it == entries_.end() ? Entry{} : *it;
    if (!channel || !projectConversation(*channel, next)) {
        if (it == entries_.end())
            return false;
        entries_.erase(it);
        rebuildThreadIndex();
    } else if (it == entries_.end()) {
        entries_.push_back(std::move(next));
    } else {
        // A server echo often confirms the already visible local projection.
        if (it->unread == next.unread && it->mentioned == next.mentioned && it->urgent == next.urgent
            && it->muted == next.muted && it->lastReplyAt == next.lastReplyAt
            && it->attentionSince == next.attentionSince && it->resumeState == next.resumeState
            && it->firstUnreadPostId == next.firstUnreadPostId
            && it->readThroughPostId == next.readThroughPostId
            && it->readThroughCreateAt == next.readThroughCreateAt)
            return false;
        *it = std::move(next);
    }
    return true;
}

bool FollowingModel::projectConversation(const BackendChannel& channel, Entry& entry)
{
    const QString manualKey = manualUnreadKey(channel.id, QString());
    const bool serverUnread = conversations_.isChannelUnread(channel);
    const bool mentioned = conversations_.hasUnreadMention(channel.id);
    // Reading consumes the marker; channel acknowledgement consumes the
    // remaining unread state. Once both happened, the manual projection
    // must not depend on a later channel_viewed WebSocket echo to disappear.
    if (!manualUnreadMarkers_.contains(manualKey) && !serverUnread && !mentioned) {
        manualAttentionKeys_.remove(manualKey);
    }
    const bool manualAttention = manualAttentionKeys_.contains(manualKey);
    const bool conversation = channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel;
    // Public/private channels need an explicit per-post mention or
    // manual attention identity. A bare mention counter has no post ID,
    // and using its first unread channel post as an Attention target can
    // navigate to an unrelated, unmentioned message.
    if (!conversation && !manualAttention) {
        return false;
    }

    const bool muted = conversations_.isChannelMuted(channel);
    if (!manualAttention && (muted || (!serverUnread && !mentioned))) {
        return false;
    }

    const bool wasAttention = entry.requiresAttention();
    entry.kind = Kind::Conversation;
    entry.channelId = channel.id;
    entry.threadId.clear();
    entry.teamId.clear();
    entry.unread = serverUnread || manualAttention;
    entry.mentioned = mentioned;
    entry.muted = manualAttention ? false : muted;
    entry.unreadReplies = 0;
    entry.unreadMentions = 0;
    entry.synthetic = false;
    entry.urgent = conversations_.hasUrgentMention(channel.id);
    entry.lastReplyAt = conversations_.channelActivityTime(channel);
    if (entry.lastReplyAt == 0) {
        entry.lastReplyAt = channel.last_post_at;
    }
    const auto manualIt = manualUnreadMarkers_.constFind(manualKey);
    if (manualIt != manualUnreadMarkers_.cend()) {
        entry.resumeState = ResumeState::FirstUnread;
        entry.firstUnreadPostId = manualIt->postId;
        entry.readThroughPostId.clear();
        entry.readThroughCreateAt = 0;
    }
    noteAttentionTransition(entry, wasAttention);
    return true;
}

void FollowingModel::noteAttentionTransition(Entry& entry, bool wasAttention)
{
    const bool attention = entry.requiresAttention();
    if (!attention) {
        entry.attentionSince = 0;
        return;
    }
    if (!wasAttention || entry.attentionSince == 0) {
        entry.attentionSince = entry.lastReplyAt != 0 ? entry.lastReplyAt : nowMs();
    }
}

bool FollowingModel::manuallyUnread(const QString& channelId, const QString& threadId) const
{
    return manualUnreadMarkers_.contains(manualUnreadKey(channelId, threadId));
}

bool FollowingModel::noteIncomingPost(BackendChannel& channel,
                                      const BackendPost& post)
{
    if (!backend_ || post.id.isEmpty()) {
        return false;
    }

    bool updated = false;
    if (!post.isOwnPost()) {
        const bool rootUnreadConversation =
            conversations_.usesRootUnreadCounts(channel);
        if ((!rootUnreadConversation || post.root_id.isEmpty())) {
            if (Entry* conversation = findEntryMutable(channel.id, QString())) {
                updated = noteIncomingForResume(*conversation, post);
            }
        }
        if (!post.root_id.isEmpty()) {
            if (Entry* thread = findThreadMutable(post.root_id)) {
                updated = noteIncomingForResume(*thread, post) || updated;
            }
        }
    }

    return noteMention(channel, post) || updated;
}

bool FollowingModel::noteIncomingForResume(Entry& entry, const BackendPost& post)
{
    if (entry.resumeState != ResumeState::AtEnd) {
        return false;
    }
    if (!entry.readThroughPostId.isEmpty()
        && !isAfter(post.create_at, post.id,
                    entry.readThroughCreateAt, entry.readThroughPostId)) {
        return false;
    }

    entry.resumeState = ResumeState::FirstUnread;
    entry.firstUnreadPostId = post.id;
    return true;
}

bool FollowingModel::hasPersonalMention(const Entry& entry) const
{
    if (!entry.requiresAttention() || (!entry.mentioned && entry.unreadMentions <= 0)) return false;
    if (entry.synthetic) return entry.personalRootMention;
    const auto at = personalMentionTimes_.value(manualUnreadKey(entry.channelId, entry.threadId));
    return at && at > (entry.isThread() ? entry.lastViewedAt : conversations_.channelLastViewedTime(entry.channelId));
}

bool FollowingModel::noteMention(BackendChannel& channel, const BackendPost& post)
{
    if (!backend_ || !post.currentUserMentioned || post.isOwnPost() || post.isDeleted)
        return false;
    // A channel checkpoint cannot acknowledge a reply in a collapsed thread.
    if (post.root_id.isEmpty()) {
        const auto viewedAt = conversations_.channelLastViewedTime(channel.id);
        if (viewedAt && post.create_at <= viewedAt) return false;
    }

    // Only classify recipient-confirmed bodies at ingestion, never while sorting.
    const bool personal = personalMention_ && storage_.loginUser
        && personalMention_(post.message, storage_.loginUser->username);
    if (personal) {
        auto& at = personalMentionTimes_[manualUnreadKey(channel.id, post.root_id)];
        at = std::max(at, post.create_at);
    }
    if (!post.root_id.isEmpty() || channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel)
        return personal;

    Entry* existing = findThreadMutable(post.id);
    if (existing && !existing->synthetic) {
        return false;
    }

    if (!existing) {
        Entry entry;
        entry.kind = Kind::Thread;
        entry.channelId = channel.id;
        entry.threadId = post.id;
        entry.teamId = channel.team ? channel.team->id : QString();
        entry.synthetic = true;
        entries_.push_back(std::move(entry));
        indexLastThread();
        existing = &entries_.last();
    }

    const bool wasAttention = existing->requiresAttention();
    existing->authorId = post.user_id;
    existing->message = post.message;
    existing->lastReplyAt = post.create_at;
    existing->unreadMentions = 1;
    existing->mentioned = true;
    existing->personalRootMention = personal;
    existing->urgent = post.priority == QLatin1String("urgent");
    existing->muted = conversations_.isChannelMuted(channel);
    noteAttentionTransition(*existing, wasAttention);
    return true;
}

void FollowingModel::acknowledgeVisibleSyntheticMention(
    const QString& channelId, const QString& postId)
{
    if (channelId.isEmpty() || postId.isEmpty()) {
        return;
    }
    // Synthetic root mentions are post-scoped. Marking the whole channel
    // viewed here would incorrectly consume other mentions outside the
    // activated window's viewport.
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->synthetic && it->isThread()
            && it->channelId == channelId && it->threadId == postId) {
            entries_.erase(it);
            rebuildThreadIndex();
            emit changed(channelId);
            return;
        }
    }
}

void FollowingModel::channelViewed(const QString& channelId, quint64 viewedAt)
{
    // A delayed explicit acknowledgement must leave newer markers intact.
    const auto key = manualUnreadKey(channelId, {});
    if (personalMentionTimes_.value(key) <= viewedAt)
        personalMentionTimes_.remove(key);
    const auto marker = manualUnreadMarkers_.constFind(key);
    if (marker == manualUnreadMarkers_.cend() || marker->createAt <= viewedAt) {
        manualUnreadMarkers_.remove(key);
        manualAttentionKeys_.remove(key);
    }
    const auto before = entries_.size();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& row) {
        return row.synthetic && row.channelId == channelId && row.lastReplyAt <= viewedAt;
    }), entries_.end());
    const bool removed = entries_.size() != before;
    if (removed) rebuildThreadIndex();
    if (syncConversation(channelId) || removed)
        emit changed(channelId);
}

QString FollowingModel::manualUnreadPostId(const QString& channelId, const QString& threadId) const
{
    return manualUnreadMarkers_.value(manualUnreadKey(channelId, threadId)).postId;
}

void FollowingModel::markPostUnread(const QString& channelId,
                                           const QString& threadId,
                                           const QString& postId,
                                           uint64_t createAt)
{
    if (channelId.isEmpty() || postId.isEmpty()) {
        return;
    }

    const QString key = manualUnreadKey(channelId, threadId);
    manualUnreadMarkers_.insert(
        key, ManualUnreadMarker {channelId, threadId, postId, createAt});
    manualAttentionKeys_.insert(key);

    if (threadId.isEmpty()) {
        if (syncConversation(channelId))
            emit changed(channelId);
        return;
    }

    Entry* entry = findThreadMutable(threadId);
    if (!entry) {
        Entry created;
        created.kind = Kind::Thread;
        created.channelId = channelId;
        created.threadId = threadId;
        if (BackendChannel* channel = storage_.getChannelById(channelId)) {
            created.teamId = channel->team ? channel->team->id : QString();
        }
        entries_.push_back(std::move(created));
        indexLastThread();
        entry = &entries_.last();
    }

    const bool wasAttention = entry->requiresAttention();
    entry->unreadReplies = std::max(1, entry->unreadReplies);
    entry->resumeState = ResumeState::FirstUnread;
    entry->firstUnreadPostId = postId;
    entry->readThroughPostId.clear();
    entry->readThroughCreateAt = 0;
    entry->readAcknowledgementPending = false;
    entry->readAcknowledgementAt = 0;
    entry->lastReplyAt = std::max(entry->lastReplyAt, createAt);
    entry->muted = false;
    noteAttentionTransition(*entry, wasAttention);
    emit changed(channelId);
}

void FollowingModel::scheduleThreadRefresh()
{
    threadSnapshotDirty_ = true;
    if (backend_ && catalogReady_ && !threadRefreshTimer_.isActive()) {
        threadRefreshTimer_.start();
    }
}

void FollowingModel::ensureThreadsFresh()
{
    if (threadSnapshotDirty_) {
        scheduleThreadRefresh();
    }
}

void FollowingModel::noteThreadUpdated()
{
    scheduleThreadRefresh();
}

void FollowingModel::refreshThreads()
{
    if (!backend_ || !catalogReady_)
        return;
    if (threadRefreshInFlight_) {
        threadRefreshRequested_ = true;
        threadSnapshotDirty_ = true;
        return;
    }

    threadRefreshRequested_ = false;
    threadSnapshotDirty_ = false;

    QPointer<FollowingModel> guard(this);
    auto cursor = std::make_shared<ThreadFollowService::FollowingCursor>();
    threadRefreshInFlight_ = cursor;
    ThreadFollowService::instance(*backend_).queryFollowingThreads(
        [guard, cursor, generation = sessionGeneration_](bool success,
                                                 QVector<ThreadFollowService::ThreadSummary> threads) {
            if (!guard || guard->sessionGeneration_ != generation) {
                return;
            }
            guard->threadRefreshInFlight_.reset();
            if (success && !guard->threadSnapshotDirty_) {
                if (!cursor->ignored.isEmpty()) {
                    threads.erase(std::remove_if(threads.begin(), threads.end(), [&](const Summary& row) {
                        return cursor->ignored.contains(row.id);
                    }), threads.end());
                    cursor->ignored.clear();
                }
                ThreadFollowService::instance(*guard->backend_).acceptFollowingSnapshot(threads);
                if (guard->tree_ && guard->recentCursor_ && guard->recentCursor_->teams != cursor->teams) {
                    guard->resetPages();
                    guard->tree_->cursor.reset();
                    guard->tree_->coveredSince.clear();
                }
                guard->recentCursor_ = cursor;
                if (guard->tree_ && guard->tree_->since) {
                    for (const auto& thread : std::as_const(threads)) {
                        guard->tree_->newFollows.remove(thread.id);
                        guard->tree_->stale.remove(thread.id);
                        if (thread.lastReplyAt >= guard->tree_->since)
                            guard->rememberTreeRow(thread);
                    }
                    guard->resolveNewFollows();
                }
                const auto channels = guard->applyThreadSnapshot(std::move(threads));
                if (guard->tree_) emit guard->threadSnapshotReady(channels);
                if (!guard) return;
                emit guard->changed({});
                if (!guard) return;
            } else {
                // Keep the previous authoritative snapshot if a realtime
                // mutation occurred during the request or the request failed.
                // A later refresh can retry failure without looping on 500s.
                guard->threadSnapshotDirty_ = true;
            }

            if (guard->threadRefreshRequested_) {
                guard->threadRefreshRequested_ = false;
                guard->scheduleThreadRefresh();
            } else if (success && guard->threadSnapshotDirty_) {
                guard->scheduleThreadRefresh();
            }
        }, cursor);
}

QSet<QString> FollowingModel::applyThreadSnapshot(
    QVector<ThreadFollowService::ThreadSummary> threads)
{
    QVector<Entry> next;
    next.reserve(entries_.size() + threads.size());

    // Conversations are not part of the CRT response.
    for (const Entry& entry : std::as_const(entries_)) {
        if (!entry.isThread()) {
            next.push_back(entry);
        }
    }

    // The unread overlay and retained manual roots can be much larger than one page.
    QHash<QString, int> positions;
    positions.reserve(threads.size());
    for (const ThreadFollowService::ThreadSummary& thread : std::as_const(threads)) {
        if (thread.id.isEmpty() || thread.channelId.isEmpty()) {
            continue;
        }

        const int existingNextIndex = positions.value(thread.id, -1);
        Entry entry;
        if (const Entry* old = findThread(thread.id)) {
            entry = *old;
        }
        const bool wasAttention = entry.requiresAttention();
        const bool readPending = entry.readAcknowledgementPending;

        entry.kind = Kind::Thread;
        entry.channelId = thread.channelId;
        entry.threadId = thread.id;
        entry.teamId = thread.teamId;
        entry.authorId = thread.authorId;
        entry.message = thread.message;
        entry.hasAttachment = thread.hasAttachment;
        entry.lastViewedAt = thread.lastViewedAt;
        entry.lastReplyAt = thread.lastReplyAt;
        entry.unreadReplies = thread.unreadReplies;
        entry.unreadMentions = thread.unreadMentions;
        entry.mentioned = thread.unreadMentions > 0;
        entry.urgent = thread.urgent;
        entry.synthetic = false;

        BackendChannel* channel = storage_.getChannelById(thread.channelId);
        entry.muted = channel
            ? conversations_.isChannelMuted(*channel)
            : false;

        const QString manualKey = manualUnreadKey(entry.channelId, entry.threadId);
        const auto mention = personalMentionTimes_.find(manualKey);
        if (mention != personalMentionTimes_.end() && mention.value() <= entry.lastViewedAt)
            personalMentionTimes_.erase(mention);
        const bool manualAttention = manualAttentionKeys_.contains(manualKey);
        const auto manualIt = manualUnreadMarkers_.constFind(manualKey);
        if (manualAttention) {
            entry.unreadReplies = std::max(1, entry.unreadReplies);
            if (manualIt != manualUnreadMarkers_.cend()) {
                entry.resumeState = ResumeState::FirstUnread;
                entry.firstUnreadPostId = manualIt->postId;
                entry.readThroughPostId.clear();
                entry.readThroughCreateAt = 0;
            }
        }

        if (readPending) {
            if (entry.unreadReplies <= 0 && entry.unreadMentions <= 0) {
                entry.readAcknowledgementPending = false;
                entry.readAcknowledgementAt = 0;
            } else if (entry.lastReplyAt <= entry.readAcknowledgementAt) {
                // This can be a CRT response that started before our read PUT.
                entry.unreadReplies = 0;
                entry.unreadMentions = 0;
                entry.mentioned = false;
                entry.readAcknowledgementPending = true;
            } else {
                // A genuinely newer reply arrived after the local read watermark.
                entry.readAcknowledgementPending = false;
                entry.readAcknowledgementAt = 0;
            }
        }

        noteAttentionTransition(entry, wasAttention);
        if (existingNextIndex >= 0) {
            next[existingNextIndex] = std::move(entry);
        } else {
            positions.insert(thread.id, int(next.size()));
            next.push_back(std::move(entry));
        }
    }

    // A locally requested Mark as unread is authoritative for this client
    // until the lower-edge read rule consumes it. A followed-thread snapshot
    // may have started before set_unread, and a non-followed thread may not
    // appear in that snapshot at all, so retain such entries explicitly.
    for (const Entry& old : std::as_const(entries_)) {
        if (!old.isThread()
            || !manualAttentionKeys_.contains(manualUnreadKey(old.channelId, old.threadId))) {
            continue;
        }
        if (!positions.contains(old.threadId)) {
            positions.insert(old.threadId, int(next.size()));
            next.push_back(old);
        }
    }

    for (const auto& old : std::as_const(entries_)) {
        if (old.isThread() && old.synthetic && !positions.contains(old.threadId)) {
            positions.insert(old.threadId, int(next.size()));
            next.push_back(old);
        }
    }

    if (!tree_) {
        entries_ = std::move(next);
        return {};
    }
    QSet<QString> channels;
    for (const auto& old : std::as_const(entries_)) {
        if (!old.isThread()) continue;
        const int index = positions.value(old.threadId, -1);
        if (index < 0) {
            channels.insert(old.channelId);
            continue;
        }
        const auto& row = next.at(index);
        if (row.channelId != old.channelId || row.lastReplyAt != old.lastReplyAt
            || row.authorId != old.authorId || row.message != old.message
            || row.hasAttachment != old.hasAttachment || row.synthetic != old.synthetic
            || row.unreadMentions != old.unreadMentions || row.requiresAttention() != old.requiresAttention()) {
            channels.insert(old.channelId);
            channels.insert(row.channelId);
        }
    }
    for (auto it = positions.cbegin(); it != positions.cend(); ++it)
        if (!tree_->byId.contains(it.key())) channels.insert(next.at(it.value()).channelId);
    entries_ = std::move(next);
    rebuildThreadIndex();
    return channels;
}

bool FollowingModel::isAfter(uint64_t lhsCreateAt,
                             const QString& lhsId,
                             uint64_t rhsCreateAt,
                             const QString& rhsId)
{
    if (lhsCreateAt != rhsCreateAt) {
        return lhsCreateAt > rhsCreateAt;
    }
    return lhsId > rhsId;
}

QString FollowingModel::nextCachedPostId(const BackendChannel& channel,
                                         const QString& threadId,
                                         const BackendPost& after,
                                         bool rootOnlyConversation) const
{
    rootOnlyConversation = rootOnlyConversation && threadId.isEmpty();
    const auto readRoots = rootOnlyConversation ? conversations_.readRoots(channel.id) : QHash<QString, quint64>{};
    const BackendPost* next = nullptr;
    for (const auto& handle : channel.posts) {
        const BackendPost& candidate = *handle;
        if (candidate.isDeleted || candidate.id.isEmpty()) {
            continue;
        }
        if (rootOnlyConversation && (!candidate.root_id.isEmpty() || readRoots.contains(candidate.id))) {
            continue;
        }
        if (!threadId.isEmpty()
            && candidate.id != threadId
            && candidate.root_id != threadId) {
            continue;
        }
        if (!isAfter(candidate.create_at, candidate.id,
                     after.create_at, after.id)) {
            continue;
        }
        if (!next
            || isAfter(next->create_at, next->id,
                       candidate.create_at, candidate.id)) {
            next = &candidate;
        }
    }
    return next ? next->id : QString();
}

void FollowingModel::observeVisiblePost(ConversationsManager& conversations,
                        BackendChannel& channel, const QString& rootId,
                        const BackendPost& post, bool sourceTailRead,
                        bool positionAuthoritative)
{
    const bool rootUnreadConversation = conversations.usesRootUnreadCounts(channel);
    const bool direct = channel.type == BackendChannel::directChannel
        || channel.type == BackendChannel::groupChannel;
    if (!rootId.isEmpty()) {
        const bool threadAtEnd = sourceTailRead && positionAuthoritative;
        const auto* entry = findEntry(channel.id, rootId);
        const bool shouldAcknowledge = threadAtEnd && entry
            && (entry->requiresAttention()
                || entry->resumeState == ResumeState::FirstUnread);
        const QString teamId = entry ? entry->teamId : QString();

        observeReadThrough(channel.id, rootId, post, threadAtEnd);
        if (shouldAcknowledge && !teamId.isEmpty()) {
            const auto* current = findEntry(channel.id, rootId);
            if (current && current->resumeState == ResumeState::AtEnd)
                markThreadRead(teamId, rootId);
        }

        // CRT replies belong to a separate unread domain.
        if (direct && !rootUnreadConversation) {
            const bool channelAtEnd = threadAtEnd
                && (channel.last_post_at == 0 || post.create_at >= channel.last_post_at);
            observeReadThrough(channel.id, QString(), post, channelAtEnd);
            if (channelAtEnd)
                conversations.acknowledgeChannelRead(channel);
        }
        return;
    }

    bool channelAtEnd = sourceTailRead && positionAuthoritative;
    if (direct) {
        const auto tail = rootUnreadConversation ? channel.last_root_post_at : channel.last_post_at;
        channelAtEnd = channelAtEnd && (tail == 0 || post.create_at >= tail);
    }
    const bool unreadBefore = conversations.isChannelUnread(channel);
    const bool mentionedBefore = conversations.hasUnreadMention(channel.id);
    observeReadThrough(channel.id, QString(), post, channelAtEnd, rootUnreadConversation);
    if (channelAtEnd)
        conversations.acknowledgeChannelRead(channel);

    const auto* remaining = findEntry(channel.id);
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

bool FollowingModel::checkpointReadThrough(ConversationsManager& conversations,
                                            const QString& channelId, const QString& rootId,
                                            quint64 timestamp, const QString& nextUnreadPostId,
                                            const std::function<void(bool)>& completed)
{
    if (!backend_)
        return false;
    if (!rootId.isEmpty()) {
        const auto* entry = findEntry(channelId, rootId);
        if (!entry || entry->teamId.isEmpty() || entry->lastViewedAt >= timestamp)
            return false;
        ThreadFollowService::instance(*backend_).markThreadReadThrough(
            entry->teamId, rootId, timestamp, completed);
        return true;
    }

    if (nextUnreadPostId.isEmpty() || conversations.channelLastViewedTime(channelId) >= timestamp)
        return false;
    conversations.checkpointChannelRead(channelId, nextUnreadPostId, completed);
    return true;
}

void FollowingModel::reconcileReadCheckpoint(ConversationsManager& conversations,
                                               BackendChannel& channel,
                                               const QString& rootId,
                                               quint64 observedAuthoritativeTailAt)
{
    if (!rootId.isEmpty()) {
        refreshThreads();
        if (observedAuthoritativeTailAt) {
            if (const auto* entry = findEntry(channel.id, rootId)) {
                if (!entry->teamId.isEmpty() && entry->lastReplyAt <= observedAuthoritativeTailAt)
                    markThreadRead(entry->teamId, rootId);
            }
        }
        return;
    }

    // The checkpoint response already published channelActivityChanged.
    const auto tailAt = conversations.usesRootUnreadCounts(channel)
        ? channel.last_root_post_at : channel.last_post_at;
    if (observedAuthoritativeTailAt && tailAt <= observedAuthoritativeTailAt)
        conversations.acknowledgeChannelRead(channel);
}

void FollowingModel::requestMarkUnread(ConversationsManager& conversations,
                                       BackendChannel& channel, const QString& rootId,
                                       const QString& postId, quint64 createAt,
                                       const QString& teamContextId,
                                       const std::function<void(bool)>& completed)
{
    if (!backend_) {
        if (completed)
            completed(false);
        return;
    }
    // The account model, not the requesting viewport, commits server-backed
    // unread state. A closed/replaced view cannot lose the confirmed marker.
    QPointer<FollowingModel> guard(this);
    const auto generation = sessionGeneration_;
    const auto finish = [guard, generation, channelId = channel.id, rootId,
                         postId, createAt, completed](bool success) {
        if (!guard || guard->sessionGeneration_ != generation) {
            if (completed)
                completed(false);
            return;
        }
        if (success) {
            guard->markPostUnread(channelId, rootId, postId, createAt);
            if (!rootId.isEmpty())
                guard->refreshThreads();
        }
        if (completed)
            completed(success);
    };
    if (rootId.isEmpty()) {
        conversations.markPostUnread(postId, finish);
        return;
    }
    QString teamId;
    if (const auto* entry = findEntry(channel.id, rootId))
        teamId = entry->teamId;
    if (teamId.isEmpty() && channel.team)
        teamId = channel.team->id;
    if (teamId.isEmpty())
        teamId = teamContextId;
    ThreadFollowService::instance(*backend_).markThreadUnread(teamId, rootId, postId, finish);
}

void FollowingModel::observeReadThrough(const QString& channelId,
                                        const QString& threadId,
                                        const BackendPost& post,
                                        bool sourceAtEnd,
                                        bool rootOnlyConversation)
{
    Entry* entry = findEntryMutable(channelId, threadId);
    if (!entry || post.id.isEmpty()) {
        // Deliberately do not allocate anything here. A random channel/thread
        // that is not represented by Following has no resume state to maintain.
        return;
    }

    const QString manualKey = manualUnreadKey(channelId, threadId);
    const auto manualIt = manualUnreadMarkers_.constFind(manualKey);
    const bool consumedManualMarker = manualIt != manualUnreadMarkers_.cend()
        && (post.id == manualIt->postId
            || isAfter(post.create_at, post.id, manualIt->createAt, manualIt->postId));
    const auto publishMarkerConsumption = [&] {
        if (consumedManualMarker) {
            if (threadId.isEmpty()) syncConversation(channelId);
            emit changed(channelId);
        }
    };
    if (consumedManualMarker) {
        manualUnreadMarkers_.remove(manualKey);
    }

    const bool sameBoundary = entry->readThroughPostId == post.id;
    if (!entry->readThroughPostId.isEmpty() && !sameBoundary
        && !isAfter(post.create_at, post.id,
                    entry->readThroughCreateAt, entry->readThroughPostId)) {
        publishMarkerConsumption();
        return;
    }

    BackendChannel* channel = storage_.getChannelById(channelId);
    if (!channel) {
        publishMarkerConsumption();
        return;
    }

    const ResumeState oldState = entry->resumeState;
    const QString oldFirstUnread = entry->firstUnreadPostId;
    const QString oldReadThrough = entry->readThroughPostId;
    const uint64_t oldReadThroughCreateAt = entry->readThroughCreateAt;

    entry->readThroughPostId = post.id;
    entry->readThroughCreateAt = post.create_at;

    const QString nextPostId = nextCachedPostId(
        *channel, threadId, post, rootOnlyConversation);
    if (!nextPostId.isEmpty()) {
        entry->resumeState = ResumeState::FirstUnread;
        entry->firstUnreadPostId = nextPostId;
    } else if (sourceAtEnd) {
        entry->resumeState = ResumeState::AtEnd;
        entry->firstUnreadPostId.clear();
    } else {
        // The logical source says there is more content but has not materialized
        // the next semantic identity yet. Retain the high-water boundary only.
        entry->resumeState = ResumeState::Unknown;
        entry->firstUnreadPostId.clear();
    }

    if (consumedManualMarker) {
        // Sidebar acknowledgement may have arrived before this visibility pass.
        // Marker consumption itself must publish the resulting projection too.
        publishMarkerConsumption();
    } else if (oldState != entry->resumeState
        || oldFirstUnread != entry->firstUnreadPostId
        || oldReadThrough != entry->readThroughPostId
        || oldReadThroughCreateAt != entry->readThroughCreateAt) {
        emit changed(channelId);
    }
}

void FollowingModel::markThreadRead(const QString& teamId,
                                    const QString& threadId,
                                    std::function<void(bool)> callback,
                                    bool explicitRead)
{
    if (!backend_ || teamId.isEmpty() || threadId.isEmpty()) {
        if (callback) {
            callback(false);
        }
        return;
    }

    QString manualKey;
    const auto* current = findThread(threadId);
    const uint64_t explicitBoundary = explicitRead && current ? current->lastReplyAt : 0;
    if (explicitRead && !explicitBoundary) {
        if (callback) callback(false);
        return;
    }
    if (Entry* entry = findThreadMutable(threadId)) {
        manualKey = manualUnreadKey(entry->channelId, threadId);
        entry->unreadReplies = 0;
        entry->unreadMentions = 0;
        entry->mentioned = false;
        entry->attentionSince = 0;
        entry->readAcknowledgementPending = true;
        // CRT snapshots and post create_at/last_reply_at values live on the
        // server timeline. Comparing them with the client's wall clock makes a
        // small clock skew resurrect a tail that was already visibly consumed.
        entry->readAcknowledgementAt = explicitRead ? entry->lastReplyAt
            : (entry->readThroughCreateAt != 0 ? entry->readThroughCreateAt : entry->lastReplyAt);
        if (personalMentionTimes_.value(manualKey) <= entry->readAcknowledgementAt)
            personalMentionTimes_.remove(manualKey);
        emit changed(entry->channelId);
    }

    QPointer<FollowingModel> guard(this);
    auto completed = [guard, generation = sessionGeneration_, threadId, manualKey,
                      explicitRead, explicitBoundary, callback = std::move(callback)](bool success) mutable {
            if (!guard || guard->sessionGeneration_ != generation) {
                return;
            }

            if (!success) {
                if (Entry* entry = guard->findThreadMutable(threadId)) {
                    entry->readAcknowledgementPending = false;
                    entry->readAcknowledgementAt = 0;
                }
            } else if (!manualKey.isEmpty()) {
                const auto marker = guard->manualUnreadMarkers_.constFind(manualKey);
                const bool newerMarker = explicitRead
                    && marker != guard->manualUnreadMarkers_.cend()
                    && marker->createAt > explicitBoundary;
                if (!newerMarker) {
                    guard->manualUnreadMarkers_.remove(manualKey);
                    guard->manualAttentionKeys_.remove(manualKey);
                    if (explicitRead) {
                        if (auto* entry = guard->findThreadMutable(threadId);
                            entry && entry->lastReplyAt <= explicitBoundary) {
                            entry->resumeState = ResumeState::AtEnd;
                            entry->firstUnreadPostId.clear();
                            entry->readThroughPostId.clear();
                            entry->readThroughCreateAt = 0;
                            emit guard->changed(entry->channelId);
                        }
                    }
                }
            }

            // On failure the retained manual-attention key makes the next CRT
            // snapshot restore the unread thread. On success the server snapshot
            // confirms and retires the optimistic read acknowledgement.
            guard->scheduleThreadRefresh();

            if (callback) {
                callback(success);
            }
        };
    auto& service = ThreadFollowService::instance(*backend_);
    if (explicitBoundary)
        service.markThreadReadThrough(teamId, threadId, explicitBoundary, std::move(completed));
    else
        service.markThreadRead(teamId, threadId, std::move(completed));
}


} // namespace Mattermost
