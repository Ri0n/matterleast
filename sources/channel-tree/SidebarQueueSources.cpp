#include "SidebarQueueSources.h"

#include <utility>
#include <algorithm>

#include "SidebarQueueRows.h"
#include "SidebarItem.h"
#include "FollowingPresentation.h"

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/Storage.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"

namespace Mattermost {

SidebarQueueSources::SidebarQueueSources(QObject* parent, SidebarTreeModel& model,
                    std::function<void()> changed, UserChanged userChanged)
    : QObject(parent), sources_(this), model_(model), changed_(std::move(changed))
{
    const auto refresh = [this](const QString&) { changed_(); };
    connect(&sources_, &SidebarChannelSources::accountRemoved, this, refresh);
    connect(&sources_, &SidebarChannelSources::sessionChanged, this, refresh);
    connect(&sources_, &SidebarChannelSources::followingChanged, this, refresh);
    connect(&sources_, &SidebarChannelSources::channelChanged, this,
        [this](const QString&, const QString&) { changed_(); });

    const auto notify = [this, userChanged](const QString& id, const QString& userId) {
        auto* owner = account(id);
        auto* user = owner ? owner->storage()->getUserById(userId) : nullptr;
        if (!user)
            return;
        if (const auto* channel = owner->storage()->getDirectChannelByUserId(userId)) {
            const auto key = SidebarTreeModel::ScopedId{id, channel->id};
            if (model_.channelRows().contains(key)) {
                sources_.observeUser(id, *user);
                model_.setChannelRole(key, SidebarItem::PresenceRole, user->status);
                model_.setChannelRole(key, Qt::DisplayRole, channel->display_name);
            }
        }
        userChanged(id, *user);
    };
    connect(&sources_, &SidebarChannelSources::profileResolved, this, notify);
    connect(&sources_, &SidebarChannelSources::userVisualsChanged, this, notify);
    connect(&sources_, &SidebarChannelSources::userCustomStatusChanged, this, notify);
    connect(&sources_, &SidebarChannelSources::customEmojiAdded, this,
        [this, notify](const QString& id, const QString& name) {
            auto* owner = account(id);
            if (!owner)
                return;
            for (const auto& userId : sources_.observedUserIds(id))
                if (const auto* user = owner->storage()->getUserById(userId);
                    user && UserCustomStatus::name(*user) == name)
                    notify(id, userId);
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
    const QString& retainedAccountId, const FollowingModel::Entry* retainedEntry) const
{
    QVector<Row> displayEntries;
    const auto accounts = this->accounts();
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        for (const auto& entry : it.value()->following().entries()) {
            const bool explicitlyFollowedThread = entry.isThread() && !entry.synthetic;
            if (!entry.requiresAttention()
                || !attentionMuteAllowsEntry(entry.muted, explicitlyFollowedThread))
                continue;
            displayEntries.push_back(Row {it.key(), entry, true});
        }
    }

    const auto count = static_cast<uint32_t>(displayEntries.size());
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
            const FollowingModel::Entry* current = retainedAccount->following().findEntry(
                retainedEntry->channelId, retainedEntry->threadId);
            if (current
                && attentionMuteAllowsEntry(
                    current->muted, current->isThread() && !current->synthetic)) {
                displayEntries.push_back(Row { retainedAccountId, *current, false });
            } else if (!retainedEntry->isThread()) {
                BackendChannel* channel = retainedAccount->storage()->getChannelById(
                    retainedEntry->channelId);
                const bool muted = channel
                    ? retainedAccount->conversations().isChannelMuted(*channel)
                    : true;
                if (channel && !muted) {
                    FollowingModel::Entry retained = *retainedEntry;
                    retained.unread = false;
                    retained.mentioned = false;
                    retained.unreadReplies = 0;
                    retained.unreadMentions = 0;
                    retained.attentionSince = 0;
                    displayEntries.push_back(Row { retainedAccountId, std::move(retained), false });
                }
            } else if (retainedEntry->synthetic) {
                displayEntries.push_back(Row { retainedAccountId, *retainedEntry, false });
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
    const FollowingModel::Entry* retainedEntry) const
{
    struct Candidate {
        QString accountId;
        FollowingModel::Entry entry;
        QString key;
        UnreadSortKey sort;
    };

    QVector<Candidate> candidates;
    QSet<QString> projectedKeys;
    const auto accounts = this->accounts();
    for (auto accountIt = accounts.cbegin(); accountIt != accounts.cend(); ++accountIt) {
        const QString accountId = accountIt.key();
        auto* account = accountIt.value();
        const auto& model = account->following();
        for (const FollowingModel::Entry& entry : model.entries()) {
            if (!includeFollowingInUnread(entry.isThread(), entry.muted, filters)) {
                continue;
            }
            if (entry.isThread() && !account->storage()->getChannelById(entry.channelId)) {
                continue;
            }

            Candidate candidate;
            candidate.accountId = accountId;
            candidate.entry = entry;
            candidate.key = SidebarQueueSources::key(accountId, entryKey(entry));
            const bool unread = entry.requiresAttention();
            const uint64_t sortTime = unread && entry.attentionSince != 0
                ? entry.attentionSince : entry.lastReplyAt;
            candidate.sort = {unreadSortGroup(true, unread), sortTime, candidate.key};
            projectedKeys.insert(candidate.key);
            candidates.push_back(std::move(candidate));
        }

        // Add all unread public/private channels, including channels with
        // outstanding mentions: Following represents mentions as post/thread
        // rows, not necessarily as the channel conversation itself. Joined/
        // tracked membership and unread authority remain in ConversationsManager.
        // The c:<channelId> key avoids duplicate Following conversation rows.
        auto& sidebar = account->conversations();
        if (filters.channels || filters.muted) {
            for (auto it = account->storage()->channels.cbegin();
                 it != account->storage()->channels.cend(); ++it) {
                BackendChannel* channel = it.value();
                if (!channel || channel->delete_at != 0
                    || !sidebar.isChannelUnread(*channel)) {
                    continue;
                }
                const bool publicOrPrivate =
                    channel->type == BackendChannel::publicChannel
                    || channel->type == BackendChannel::privateChannel;
                const bool muted = sidebar.isChannelMuted(*channel);
                const bool mentioned = sidebar.hasUnreadMention(channel->id);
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
                const QString key = SidebarQueueSources::key(accountId, QStringLiteral("c:") + channel->id);
                if (projectedKeys.contains(key)) continue;

                Candidate candidate;
                candidate.accountId = accountId;
                candidate.entry.kind = FollowingModel::Kind::Conversation;
                candidate.entry.channelId = channel->id;
                candidate.entry.teamId = channel->team ? channel->team->id : QString();
                candidate.entry.unread = true;
                candidate.entry.mentioned = mentioned;
                candidate.entry.muted = muted;
                candidate.entry.lastReplyAt = sidebar.channelActivityTime(*channel);
                candidate.key = key;
                candidate.sort = {
                    unreadSortGroup(false, true), candidate.entry.lastReplyAt, key
                };
                projectedKeys.insert(key);
                candidates.push_back(std::move(candidate));
            }
        }
    }

    // A read DM/GM disappears from the shared model immediately. Keep only the
    // selected row in this view so an action never removes the item under the
    // pointer; this retention must not prolong its cursor/model lifetime.
    auto* retainedAccount = account(retainedAccountId);
    if (retainedAccount && filters.following
        && retainedEntry && !retainedEntry->isThread()) {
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
        if (!present && channel && (!muted || filters.muted)) {
            Candidate candidate;
            candidate.accountId = retainedAccountId;
            candidate.entry = *retainedEntry;
            candidate.entry.unread = false;
            candidate.entry.mentioned = false;
            candidate.entry.unreadReplies = 0;
            candidate.entry.unreadMentions = 0;
            candidate.entry.attentionSince = 0;
            candidate.key = key;
            candidate.sort = {
                unreadSortGroup(true, false), candidate.entry.lastReplyAt, key
            };
            candidates.push_back(std::move(candidate));
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& lhs,
                                                        const Candidate& rhs) {
        return unreadSortBefore(lhs.sort, rhs.sort);
    });

    Projection result;
    result.rows.reserve(candidates.size());
    for (auto& candidate : candidates) {
        auto* owner = account(candidate.accountId);
        if (!owner || (!candidate.entry.isThread()
            && !owner->storage()->getChannelById(candidate.entry.channelId)))
            continue;
        const bool unread = candidate.entry.requiresAttention();
        if (unread)
            ++result.count;
        result.rows.push_back({std::move(candidate.accountId), std::move(candidate.entry), unread});
    }
    return result;
}

void SidebarQueueSources::reconcile(const Projection& projection)
{
    QSet<QString> desired;
    for (const auto& row : projection.rows) {
        auto* owner = account(row.accountId);
        if (owner && (row.entry.isThread() || owner->storage()->getChannelById(row.entry.channelId)))
            desired.insert(row.key());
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

        auto* item = rows.place(row.key(), position++);
        item->setData(SidebarItem::AccountIdRole, row.accountId);
        item->setData(SidebarItem::ChannelIdRole, entry.channelId);
        item->setData(SidebarItem::ThreadIdRole, entry.threadId);
        item->setData(SidebarItem::TeamIdRole, entry.teamId);
        item->setData(SidebarItem::UnreadRole, row.attention);
        item->setData(SidebarItem::MentionedRole, entry.mentioned || entry.unreadMentions > 0);
        item->setData(SidebarItem::MutedRole, entry.muted);
        item->setData(SidebarItem::UrgentRole, entry.urgent);
        item->setData(SidebarItem::ChannelTypeRole,
                      channel ? channel->type : BackendChannel::publicChannel);
        if (entry.isThread()) {
            const QString channelName = channel ? channel->display_name : entry.channelId;
            const QString prefix = projection.attentionMode ? QString()
                : (entry.synthetic || entry.unreadMentions > 0
                    ? QStringLiteral("@ ") : QStringLiteral("\u21aa "));
            item->setText(prefix + followingThreadLabel(channelName, entry.message));
            item->setData(SidebarItem::KindRole, SidebarItem::Thread);
            item->setData(SidebarItem::IdRole, entry.threadId);
            item->setData(Qt::ToolTipRole, followingMessageToolTip(entry.message));
            item->setData(SidebarItem::PresenceRole, QVariant());
        } else {
            item->setText(channel->display_name);
            item->setData(SidebarItem::KindRole, SidebarItem::Channel);
            item->setData(SidebarItem::IdRole, channel->id);
            item->setData(Qt::ToolTipRole, channel->getTeamAndChannelName());
            auto* user = channel->type == BackendChannel::directChannel
                ? owner->storage()->getUserById(channel->name) : nullptr;
            item->setData(SidebarItem::PresenceRole, user ? QVariant(user->status) : QVariant());
            if (user) {
                sources_.observeUser(row.accountId, *user);
            } else if (projection.attentionMode && channel->type == BackendChannel::directChannel) {
                if (auto* session = backend(row.accountId)) {
                    const QPointer<SidebarQueueSources> guard(this);
                    UserProfileService::instance(*session).ensureUser(channel->name,
                        [guard](const BackendUser*) {
                            if (guard)
                                guard->changed_();
                        });
                }
            }
        }
    }
}

} // namespace Mattermost
