#include "SidebarQueueSources.h"

#include <utility>
#include <algorithm>
#include <memory>
#include <QPointer>
#include <QLoggingCategory>

#include "SidebarQueueRows.h"
#include "SidebarItem.h"
#include "FollowingPresentation.h"
#include "Settings.h"
#include "options/MLOptions.h"

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/Storage.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"

namespace Mattermost {

Q_LOGGING_CATEGORY(lcSidebarActivityTrace, "mattermost.activity.trace", QtWarningMsg)

UnreadViewFilters SidebarQueueSources::loadUnreadFilters()
{
    auto* options = MLOptions::instance();
    return {options->value<bool>(UNREAD_VIEW_FOLLOWING, UNREAD_VIEW_FOLLOWING_DEFAULT),
            options->value<bool>(UNREAD_VIEW_CHANNELS, UNREAD_VIEW_CHANNELS_DEFAULT),
            options->value<bool>(UNREAD_VIEW_MUTED, UNREAD_VIEW_MUTED_DEFAULT)};
}

void SidebarQueueSources::saveUnreadFilters(const UnreadViewFilters& filters)
{
    // Each setValue syncs to disk. Only write the switches that changed.
    const auto saved = loadUnreadFilters();
    auto* options = MLOptions::instance();
    if (saved.following != filters.following)
        options->setValue(UNREAD_VIEW_FOLLOWING, filters.following);
    if (saved.channels != filters.channels)
        options->setValue(UNREAD_VIEW_CHANNELS, filters.channels);
    if (saved.muted != filters.muted)
        options->setValue(UNREAD_VIEW_MUTED, filters.muted);
}

SidebarQueueSources::SidebarQueueSources(QObject* parent, SidebarTreeModel& model,
                    std::function<void()> changed, UserChanged userChanged,
                    std::function<void()> previewEmojiChanged)
    : QObject(parent), sources_(this), model_(model), changed_(std::move(changed))
{
    sources_.bindUserData(model_);
    auto* options = MLOptions::instance();
    connect(options->optionObject<int>(ACTIVITY_DIVIDERS, -1),
            &MLOptionObject::changed, this, [this] { changed_(); });
    for (const auto& setting : ActivitySettings) {
        connect(options->optionObject<bool>(setting.enabled, setting.enabledDefault),
                &MLOptionObject::changed, this, [this] { changed_(); });
        connect(options->optionObject<int>(setting.priority, setting.priorityDefault),
                &MLOptionObject::changed, this, [this] { changed_(); });
    }
    const auto refresh = [this](const QString&) { changed_(); };
    connect(&sources_, &SidebarChannelSources::accountRemoved, this, refresh);
    connect(&sources_, &SidebarChannelSources::sessionChanged, this, refresh);
    connect(&sources_, &SidebarChannelSources::followingChanged, this, refresh);
    connect(&sources_, &SidebarChannelSources::directConversationsChanged, this, refresh);
    // Ordinary channels have no Following row and do not affect the DM directory.
    connect(&sources_, &SidebarChannelSources::channelActivityChanged, this,
        [this](const QString& id, const QString& channelId) {
            const auto* owner = account(id);
            const auto* channel = owner ? owner->storage()->getChannelById(channelId) : nullptr;
            if (channel && channel->type != BackendChannel::directChannel
                && channel->type != BackendChannel::groupChannel)
                changed_();
        });
    connect(&sources_, &SidebarChannelSources::catalogReady, this, refresh);
    connect(&sources_, &SidebarChannelSources::categoriesChanged, this,
        [this](const QString&, const QString&) { changed_(); });
    connect(&sources_, &SidebarChannelSources::channelChanged, this,
        [this](const QString&, const QString&) { changed_(); });

    const auto notify = [this, userChanged](const QString& id, const QString& userId) {
        auto* owner = account(id);
        auto* user = owner ? owner->storage()->getUserById(userId) : nullptr;
        if (!user)
            return;
        if (const auto* channel = owner->storage()->getDirectChannelByUserId(userId);
            channel && model_.channelRows().contains({id, channel->id}))
            userChanged(id, *user);
    };
    connect(&sources_, &SidebarChannelSources::profileResolved, this, notify);
    connect(&sources_, &SidebarChannelSources::userAvatarChanged, this, notify);
    connect(&sources_, &SidebarChannelSources::userCustomStatusChanged, this, notify);
    connect(&sources_, &SidebarChannelSources::customEmojiAdded, this,
        [this, notify, previewEmojiChanged = std::move(previewEmojiChanged)](const QString& id, const QString& name) {
            auto* owner = account(id);
            if (!owner)
                return;
            for (const auto& userId : sources_.observedUserIds(id))
                if (const auto* user = owner->storage()->getUserById(userId);
                    user && UserCustomStatus::name(*user) == name)
                    notify(id, userId);
            if (previewEmojiChanged)
                previewEmojiChanged();
        });
}

QString SidebarQueueSources::key(const QString& accountId, const QString& destination)
{
    return accountId + QChar(0x1f) + destination;
}

SidebarQueueSources::Accounts SidebarQueueSources::accounts() const
{
    Accounts result;
    for (const auto& id : sources_.ids())
        if (auto* owner = account(id))
            result.insert(id, owner);
    return result;
}

void SidebarQueueSources::setAccounts(const Accounts& accounts)
{
    for (const auto& id : sources_.ids())
        if (account(id) != accounts.value(id) || !account(id))
            sources_.detach(id, false);
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it)
        if (it.value() && it.key() == it.value()->id())
            sources_.watchAccount(*it.value());
}

void SidebarQueueSources::refreshThreads()
{
    for (auto* owner : accounts())
        owner->following().ensureThreadsFresh();
}


QString SidebarQueueSources::entryKey(const FollowingModel::Entry& entry)
{
    return entry.isThread()
        ? QStringLiteral("t:") + entry.threadId
        : QStringLiteral("c:") + entry.channelId;
}

SidebarQueueSources::Projection SidebarQueueSources::projectAttention(
    const QString& retainedAccountId, const FollowingModel::Entry* retainedEntry, bool includeRows) const
{
    QVector<Row> displayEntries;
    uint32_t count = 0;
    const auto accounts = this->accounts();
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        for (const auto& entry : it.value()->following().entries()) {
            const bool explicitlyFollowedThread = entry.isThread() && !entry.synthetic;
            if (!entry.requiresAttention()
                || !attentionMuteAllowsEntry(entry.muted, explicitlyFollowedThread))
                continue;
            ++count;
            if (includeRows)
                displayEntries.push_back(Row {it.key(), entry, true});
        }
    }

    if (!includeRows)
        return {{}, count, true};

    auto* retainedAccount = account(retainedAccountId);
    if (retainedAccount && retainedEntry) {
        const QString retainedKey = SidebarQueueSources::key(retainedAccountId, entryKey(*retainedEntry));
        bool alreadyPresent = false;
        for (const Row& display : std::as_const(displayEntries)) {
            if (display.key() == retainedKey) {
                alreadyPresent = true;
                break;
            }
        }

        if (!alreadyPresent) {
            // Retention preserves the destination and label, not the old
            // attention state. A consumed synthetic mention no longer has a
            // live entry from which to obtain updated unread/mention flags.
            const auto retainRead = [&](FollowingModel::Entry entry) {
                entry.unread = false;
                entry.mentioned = false;
                entry.unreadReplies = 0;
                entry.unreadMentions = 0;
                entry.attentionSince = 0;
                displayEntries.push_back(Row {retainedAccountId, std::move(entry), false});
            };
            const FollowingModel::Entry* current = retainedAccount->following().findEntry(
                retainedEntry->channelId, retainedEntry->threadId);
            if (current
                && attentionMuteAllowsEntry(
                    current->muted, current->isThread() && !current->synthetic)) {
                retainRead(*current);
            } else if (!retainedEntry->isThread()) {
                BackendChannel* channel = retainedAccount->storage()->getChannelById(
                    retainedEntry->channelId);
                const bool muted = channel
                    ? retainedAccount->conversations().isChannelMuted(*channel)
                    : true;
                if (channel && !muted)
                    retainRead(*retainedEntry);
            } else if (retainedEntry->synthetic) {
                retainRead(*retainedEntry);
            }
        }
    }

    std::sort(displayEntries.begin(), displayEntries.end(),
              [](const Row& lhs, const Row& rhs) {
        const uint64_t lhsTime = lhs.entry.attentionSince != 0
            ? lhs.entry.attentionSince : lhs.entry.lastReplyAt;
        const uint64_t rhsTime = rhs.entry.attentionSince != 0
            ? rhs.entry.attentionSince : rhs.entry.lastReplyAt;
        if (lhsTime != rhsTime) {
            return lhsTime > rhsTime;
        }
        if (lhs.entry.isThread() != rhs.entry.isThread()) {
            return lhs.entry.isThread();
        }
        return lhs.key() < rhs.key();
    });

    return {std::move(displayEntries), count, true};
}

SidebarQueueSources::Projection SidebarQueueSources::projectUnread(
    const UnreadViewFilters& filters, const QString& retainedAccountId,
    const FollowingModel::Entry* retainedEntry, bool includeRows, int extraDirect) const
{
    struct Candidate {
        QString accountId;
        FollowingModel::Entry entry;
        QString key;
        UnreadSortKey sort;
    };

    ActivityOrder order {};
    static_assert(std::size(ActivitySettings) == order.size());
    if (includeRows) {
        auto* options = MLOptions::instance();
        for (size_t i = 0; i < order.size(); ++i) {
            const auto& setting = ActivitySettings[i];
            order[i] = {
                qBound(1, options->value<int>(setting.priority, setting.priorityDefault), 99),
                options->value<bool>(setting.enabled, setting.enabledDefault)
            };
        }
        assignActivitySections(order, options->value<int>(ACTIVITY_DIVIDERS, -1));
    }
    const auto sortKey = [&](Account& owner, const Candidate& candidate, bool following) {
        const auto& entry = candidate.entry;
        const auto* channel = entry.isThread() ? nullptr : owner.storage()->getChannelById(entry.channelId);
        const bool unread = entry.requiresAttention();
        const bool mentioned = entry.mentioned || entry.unreadMentions > 0;
        const bool direct = channel && channel->type == BackendChannel::directChannel;
        const bool group = channel && channel->type == BackendChannel::groupChannel;
        const bool thread = entry.isThread() && !entry.synthetic;
        const bool unreadFollowing = following && unread;
        const bool postMention = unreadFollowing && entry.synthetic;
        // Public/private conversation rows enter Following only through
        // Mark as unread, including while the server acknowledgement is pending.
        const bool manual = (unreadFollowing && channel && !direct && !group)
            || owner.following().manuallyUnread(entry.channelId, entry.threadId);
        const ActivityMatches matches {
            unreadFollowing && direct, unreadFollowing && group, unreadFollowing && thread,
            postMention && !entry.muted, manual, postMention && entry.muted, !following && unread,
            direct, group, thread, mentioned,
            (mentioned && entry.urgent) || (channel && owner.conversations().hasUrgentMention(entry.channelId)),
            mentioned && owner.following().hasPersonalMention(entry)
        };
        return unreadSortKey(order, matches, entry.lastReplyAt, candidate.key,
                             unreadFollowing && entry.isThread() ? entry.attentionSince : 0);
    };
    QVector<Candidate> candidates;
    Projection result;
    QSet<QString> projectedKeys;
    const auto accounts = this->accounts();
    for (auto accountIt = accounts.cbegin(); accountIt != accounts.cend(); ++accountIt) {
        const QString accountId = accountIt.key();
        auto* account = accountIt.value();
        const auto& model = account->following();
        auto& sidebar = account->conversations();
        qCDebug(lcSidebarActivityTrace).nospace()
            << "ACTIVITY_ACCOUNT account=" << accountId << " includeRows=" << includeRows;
        for (const FollowingModel::Entry& entry : model.entries()) {
            // Attention entries remain eligible in either ordering mode.
            // The filters govern the additional rows.
            const bool attention = entry.requiresAttention()
                && attentionMuteAllowsEntry(entry.muted, entry.isThread() && !entry.synthetic);
            if (!attention && !includeFollowingInUnread(entry.isThread(), entry.muted, filters))
                continue;
            if (!attention && entry.isThread() && !account->storage()->getChannelById(entry.channelId))
                continue;

            const QString key = SidebarQueueSources::key(accountId, entryKey(entry));
            if (projectedKeys.contains(key)) {
                if (attention)
                    qCDebug(lcSidebarActivityTrace).nospace()
                        << "ACTIVITY_SKIPPED account=" << accountId << " channel=" << entry.channelId
                        << " thread=" << entry.threadId << " reason=duplicate";
                continue;
            }
            projectedKeys.insert(key);
            if (!entry.isThread() && !account->storage()->getChannelById(entry.channelId)) {
                if (attention)
                    qCDebug(lcSidebarActivityTrace).nospace()
                        << "ACTIVITY_SKIPPED account=" << accountId << " channel=" << entry.channelId
                        << " thread=" << entry.threadId << " reason=missing-channel";
                continue;
            }
            if (attention) {
                ++result.attentionCount;
                qCDebug(lcSidebarActivityTrace).nospace()
                    << "ACTIVITY_ENTRY account=" << accountId << " channel=" << entry.channelId
                    << " thread=" << entry.threadId;
            }
            const bool unread = entry.requiresAttention();
            if (unread)
                ++result.count;
            if (!includeRows)
                continue;

            Candidate candidate;
            candidate.accountId = accountId;
            candidate.entry = entry;
            candidate.key = key;
            if (!entry.isThread()) {
                const auto* channel = account->storage()->getChannelById(entry.channelId);
                candidate.entry.lastReplyAt = sidebar.channelLastMessageTime(*channel);
            }
            candidate.sort = sortKey(*account, candidate, true);
            candidates.push_back(std::move(candidate));
        }

        if (includeRows && filters.following) {
            for (const auto& entry : model.olderThreads()) {
                const auto key = SidebarQueueSources::key(accountId, entryKey(entry));
                const auto* channel = account->storage()->getChannelById(entry.channelId);
                if (!channel || projectedKeys.contains(key))
                    continue;
                projectedKeys.insert(key);
                Candidate candidate{accountId, entry, key, {}};
                candidate.entry.muted = sidebar.isChannelMuted(*channel);
                candidate.sort = sortKey(*account, candidate, true);
                candidates.push_back(std::move(candidate));
            }
        }

        // Add all unread public/private channels, including channels with
        // outstanding mentions: Following represents mentions as post/thread
        // rows, not necessarily as the channel conversation itself. Joined/
        // tracked membership and unread authority remain in ConversationsManager.
        // The c:<channelId> key avoids duplicate Following conversation rows.
        const auto addConversation = [&](const BackendChannel& channel, bool unread, bool muted) {
            const auto key = SidebarQueueSources::key(accountId, QStringLiteral("c:") + channel.id);
            if (projectedKeys.contains(key)) return;
            projectedKeys.insert(key);
            if (unread) ++result.count;
            if (!includeRows) return;

            Candidate candidate;
            candidate.accountId = accountId;
            candidate.entry.kind = FollowingModel::Kind::Conversation;
            candidate.entry.channelId = channel.id;
            candidate.entry.teamId = channel.team ? channel.team->id : QString();
            candidate.entry.unread = unread;
            candidate.entry.mentioned = sidebar.hasUnreadMention(channel.id);
            candidate.entry.muted = muted;
            if (!unread) candidate.entry.resumeState = FollowingModel::ResumeState::AtEnd;
            candidate.entry.lastReplyAt = sidebar.channelLastMessageTime(channel);
            candidate.key = key;
            candidate.sort = sortKey(*account, candidate, false);
            candidates.push_back(std::move(candidate));
        };
        if (filters.channels || filters.muted) {
            for (const auto& id : sidebar.unreadCandidates()) {
                const auto* channel = account->storage()->getChannelById(id);
                if (!channel || channel->delete_at != 0
                    || !sidebar.isChannelUnread(*channel)) {
                    continue;
                }
                const bool publicOrPrivate =
                    channel->type == BackendChannel::publicChannel
                    || channel->type == BackendChannel::privateChannel;
                const bool muted = sidebar.isChannelMuted(*channel);
                // Avoid scanning category membership for ineligible candidates.
                if ((muted && !filters.muted)
                    || (!muted && (!filters.channels
                                   || !publicOrPrivate))) {
                    continue;
                }
                if (!includeChannelInUnread(publicOrPrivate,
                                            sidebar.isChannelTracked(channel->id),
                                            true, muted, filters)) {
                    continue;
                }
                addConversation(*channel, true, muted);
            }
        }

        if (filters.favorites) {
            const auto ids = sidebar.favoriteChannelIds();
            for (const auto& id : ids) {
                const auto* channel = account->storage()->getChannelById(id);
                if (!channel) continue;
                const auto favorite = sidebar.activityFavorite(*channel, filters.muted);
                if (favorite != ConversationsManager::ActivityFavorite::Hidden)
                    addConversation(*channel, favorite == ConversationsManager::ActivityFavorite::Unread,
                                    sidebar.isChannelMuted(*channel));
            }
        }

        // Following deliberately drops consumed conversation cursors. Read
        // DM/GM rows are a presentation projection of the ordinary visible
        // conversation catalog instead. Never retain their read cursors.
        if (includeRows && filters.showDirect()) {
            bool more = false;
            const auto ids = sidebar.visibleDirectConversationIds(nullptr, false, extraDirect, &more);
            result.moreDirect |= more;
            for (const auto& id : ids) {
                const auto* channel = account->storage()->getChannelById(id);
                if (!channel || sidebar.isChannelUnread(*channel)
                    || sidebar.hasUnreadMention(id))
                    continue;
                const bool muted = sidebar.isChannelMuted(*channel);
                if (muted && !filters.muted)
                    continue;
                addConversation(*channel, false, muted);
            }
        }
    }

    qCDebug(lcSidebarActivityTrace).nospace()
        << "ACTIVITY_COUNTS attention=" << result.attentionCount << " unread=" << result.count
        << " includeRows=" << includeRows << " accounts=" << accounts.size();
    if (!includeRows)
        return result;

    // Retain a selected consumed mention or conversation that is no longer
    // in the ordinary visible catalog, without prolonging its model cursor.
    auto* retainedAccount = account(retainedAccountId);
    if (retainedAccount && retainedEntry
        && (filters.following || filters.showDirect() || retainedEntry->requiresAttention())
        && (!retainedEntry->isThread() || retainedEntry->synthetic)) {
        const QString key = SidebarQueueSources::key(retainedAccountId, entryKey(*retainedEntry));
        bool present = false;
        for (const Candidate& candidate : std::as_const(candidates)) {
            if (candidate.key == key) {
                present = true;
                break;
            }
        }

        BackendChannel* channel = retainedAccount->storage()->getChannelById(
            retainedEntry->channelId);
        const bool muted = channel
            ? retainedAccount->conversations().isChannelMuted(*channel)
            : true;
        const bool direct = !retainedEntry->isThread() && channel
            && (channel->type == BackendChannel::directChannel || channel->type == BackendChannel::groupChannel);
        if (!present && (channel || retainedEntry->synthetic)
            && (retainedEntry->requiresAttention() || (direct ? filters.showDirect() : filters.following))
            && (!muted || filters.muted || retainedEntry->synthetic)) {
            Candidate candidate;
            candidate.accountId = retainedAccountId;
            candidate.entry = *retainedEntry;
            candidate.entry.unread = false;
            candidate.entry.mentioned = false;
            candidate.entry.unreadReplies = 0;
            candidate.entry.unreadMentions = 0;
            candidate.entry.attentionSince = 0;
            if (channel && !candidate.entry.isThread())
                candidate.entry.lastReplyAt = retainedAccount->conversations().channelLastMessageTime(*channel);
            candidate.key = key;
            candidate.sort = sortKey(*retainedAccount, candidate, true);
            candidates.push_back(std::move(candidate));
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& lhs,
                                                        const Candidate& rhs) {
        return unreadSortBefore(lhs.sort, rhs.sort);
    });

    result.rows.reserve(candidates.size());
    for (auto& candidate : candidates) {
        auto* owner = account(candidate.accountId);
        if (!owner || (!candidate.entry.isThread()
            && !owner->storage()->getChannelById(candidate.entry.channelId)))
            continue;
        const bool unread = candidate.entry.requiresAttention();
        result.rows.push_back({std::move(candidate.accountId), std::move(candidate.entry), unread,
                               candidate.sort.section});
    }
    return result;
}

void SidebarQueueSources::markAllRead(const UnreadViewFilters& filters,
                                       std::function<void(bool)> completed)
{
    if (markingRead_)
        return;
    // Snapshot before dispatch: read events may reconcile the live model.
    const auto projection = projectUnread(filters, {}, nullptr);
    QMap<QString, QSet<QString>> channels;
    QVector<Row> threads;
    for (const auto& row : projection.rows) {
        if (!row.entry.requiresAttention())
            continue;
        if (row.entry.isThread() && !row.entry.synthetic)
            threads.append(row);
        else
            channels[row.accountId].insert(row.entry.channelId);
    }
    markingRead_ = true;
    struct Pending {
        int count = 1; // Hold until all requests have been dispatched.
        bool success = true;
    };
    auto pending = std::make_shared<Pending>();
    const QPointer<SidebarQueueSources> guard(this);
    auto finish = [guard, pending, completed](bool success) {
        pending->success &= success;
        if (--pending->count == 0 && guard) {
            guard->markingRead_ = false;
            if (completed) completed(pending->success);
        }
    };
    // A retired session can discard its pending response callbacks.
    auto requestDone = [this, pending, finish](Backend* session) {
        ++pending->count;
        auto connection = std::make_shared<QMetaObject::Connection>();
        auto once = std::make_shared<bool>(false);
        auto done = [connection, once, finish](bool success) {
            if (*once) return;
            *once = true;
            QObject::disconnect(*connection);
            finish(success);
        };
        *connection = connect(session, &Backend::sessionEnding, this,
                              [done] { done(false); });
        return done;
    };
    for (auto it = channels.cbegin(); it != channels.cend(); ++it) {
        auto* owner = account(it.key());
        auto* session = backend(it.key());
        if (!owner || !session || !session->loggedIn()) {
            pending->success = false;
            continue;
        }
        QStringList ids;
        for (const auto& id : it.value())
            if (!id.isEmpty()) ids.append(id);
        owner->conversations().markChannelsRead(ids, requestDone(session));
    }
    for (const auto& row : threads) {
        auto* owner = account(row.accountId);
        auto* session = backend(row.accountId);
        if (!owner || !session || !session->loggedIn()) {
            pending->success = false;
            continue;
        }
        const auto* entry = owner->following().findEntry(row.entry.channelId, row.entry.threadId);
        if (!entry || !entry->requiresAttention())
            continue;
        // Copy IDs before markThreadRead emits changed().
        const auto teamId = entry->teamId;
        const auto threadId = entry->threadId;
        owner->following().markThreadRead(teamId, threadId, requestDone(session), true);
    }
    finish(true);
}

void SidebarQueueSources::reconcile(const Projection& projection)
{
    QSet<QString> desired;
    const Row* previous = nullptr;
    QHash<const Row*, QString> boundaries;
    for (const auto& row : projection.rows) {
        auto* owner = account(row.accountId);
        if (!owner || (!row.entry.isThread() && !owner->storage()->getChannelById(row.entry.channelId)))
            continue;
        desired.insert(row.key());
        if (previous && !projection.attentionMode && previous->section != row.section) {
            const auto key = QStringLiteral("queue:divider:%1").arg(row.section);
            boundaries.insert(&row, key);
            desired.insert(key);
        }
        previous = &row;
    }

    SidebarQueueRows rows(model_, desired);
    int position = 0;
    for (const auto& row : projection.rows) {
        auto* owner = account(row.accountId);
        if (!owner || !desired.contains(row.key()))
            continue;
        const auto& entry = row.entry;
        auto* channel = owner->storage()->getChannelById(entry.channelId);
        if (!entry.isThread() && !channel)
            continue;
        if (channel)
            sources_.observeChannel(row.accountId, *channel);

        const auto boundary = boundaries.constFind(&row);
        if (boundary != boundaries.cend()) {
            rows.place(boundary.value(), position++, [](SidebarTreeNode& item) {
                item.setData(SidebarItem::QueueDividerRole, true);
                item.setFlags(Qt::NoItemFlags);
            });
        }

        rows.place(row.key(), position++, [&](SidebarTreeNode& item) {
            item.setData(SidebarItem::AccountIdRole, row.accountId);
            item.setData(SidebarItem::ChannelIdRole, entry.channelId);
            item.setData(SidebarItem::ThreadIdRole, entry.threadId);
            item.setData(SidebarItem::TeamIdRole, entry.teamId);
            item.setData(SidebarItem::UnreadRole, row.attention);
            item.setData(SidebarItem::MentionedRole, entry.mentioned || entry.unreadMentions > 0);
            const qulonglong mentions = entry.isThread() ? qMax(0, entry.unreadMentions)
                : owner->conversations().unreadMentionCount(entry.channelId);
            item.setData(SidebarItem::UnreadMentionCountRole, mentions);
            item.setData(SidebarItem::MutedRole, entry.muted);
            item.setData(SidebarItem::UrgentRole, entry.urgent);
            item.setData(SidebarItem::ChannelTypeRole,
                          channel ? channel->type : BackendChannel::publicChannel);
            if (entry.isThread()) {
                QString title = channel ? channel->localDisplayName() : entry.channelId;
                if (!projection.attentionMode && (entry.synthetic || entry.unreadMentions > 0))
                    title.prepend(QStringLiteral("@ "));
                item.setText(followingThreadLabel(title, entry.message));
                item.setData(SidebarItem::ThreadTitleRole, title);
                item.setData(SidebarItem::ThreadSnippetRole, compactFollowingMessage(entry.message));
                item.setData(SidebarItem::KindRole, SidebarItem::Thread);
                item.setData(SidebarItem::IdRole, entry.threadId);
                item.setData(Qt::ToolTipRole, followingMessageToolTip(entry.message));
                applySidebarUserData(item, {});
            } else {
                item.setText(channel->localDisplayName());
                item.setData(SidebarItem::KindRole, SidebarItem::Channel);
                item.setData(SidebarItem::IdRole, channel->id);
                item.setData(Qt::ToolTipRole, channel->getTeamAndChannelName());
                const auto* user = channel->type == BackendChannel::directChannel
                    ? owner->storage()->getUserById(channel->name) : nullptr;
                auto data = SidebarChannelSources::userData(user);
                if (channel->type == BackendChannel::directChannel)
                    data.id = channel->name;
                applySidebarUserData(item, data);
            }
        });
    }
}

} // namespace Mattermost
