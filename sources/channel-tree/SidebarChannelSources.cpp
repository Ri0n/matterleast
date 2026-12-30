#include "SidebarChannelSources.h"
#include "SidebarTreeModel.h"
#include "SidebarItem.h"

#include <algorithm>
#include <utility>

#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/ActiveDirectory.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/DraftService.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"

namespace Mattermost {

SidebarChannelSources::ThreadBranch SidebarChannelSources::threadBranch(
    Account& owner, const QString& channelId, quint64 since, bool includeRead,
    const QString& activeRoot, bool selected)
{
    ThreadBranch branch;
    const auto* parent = owner.storage()->getChannelById(channelId);
    if (!parent || parent->delete_at || parent == owner.storage()->sidebarPersonalChannel()
        || owner.inlineThreads(channelId)) return branch;
    const auto& model = owner.following();
    QSet<QString> seen;
    const auto add = [&](const QString& root, QString author, QString text, quint64 time,
                         int mentions, bool unread, bool attachment) {
        if (seen.contains(root)) return;
        seen.insert(root);
        const bool active = root == activeRoot;
        if (const auto* post = parent->postIdToPost.value(root)) {
            if (post->isDeleted || post->delete_at) return;
            text = post->message;
            attachment = attachment || !post->files.empty()
                || !post->props.toObject().value("attachments").toArray().isEmpty();
            author = post->user_id;
            time = std::max<quint64>(time, std::max(post->last_reply_at, post->create_at));
        }
        if (time < since && !active) return;
        if (time >= since) {
            if (!branch.oldest || time < branch.oldest) branch.oldest = time;
            branch.unread |= unread;
        }
        if (((unread && time >= since) || (active && selected))
            && (parent->type == BackendChannel::directChannel || parent->type == BackendChannel::groupChannel))
            branch.direct = true;
        if (!active && !unread && !includeRead) return;
        if (attachment && text.trimmed().isEmpty())
            text = QCoreApplication::translate("Mattermost::ChannelTree", "Attachment");
        branch.rows.append(ThreadRow{root, author, text, time, mentions, unread, active});
    };
    for (int index : model.threadIndexes(channelId)) {
        const auto& row = model.entries().at(index);
        if (row.synthetic && !model.manuallyUnread(channelId, row.threadId)) continue;
        add(row.threadId, row.authorId, row.message, row.lastReplyAt,
            row.unreadMentions, row.requiresAttention(), row.hasAttachment);
    }
    if (includeRead) {
        for (const auto& id : model.historyIds(channelId)) {
            const auto row = model.treeHistory().constFind(id);
            if (row != model.treeHistory().cend())
                add(id, row->authorId, row->message, row->lastReplyAt, 0, false, row->hasAttachment);
        }
    }
    if (!activeRoot.isEmpty()) add(activeRoot, {}, {}, 0, 0, false, false);
    return branch;
}

namespace {
QString branchKey(const SidebarTreeNode& row)
{
    const int kind = row.data(SidebarItem::KindRole).toInt();
    if (kind != SidebarItem::Team && kind != SidebarItem::Category
        && kind != SidebarItem::AccountRoot && kind != SidebarItem::SharedConversations)
        return {};
    return QString::fromUtf8(QJsonDocument(QJsonArray{kind,
        row.data(SidebarItem::AccountIdRole).toString(),
        row.data(SidebarItem::TeamIdRole).toString(),
        row.data(SidebarItem::IdRole).toString()}).toJson(QJsonDocument::Compact));
}
}

bool SidebarChannelSources::branchCollapsed(const AccountManager* manager, const SidebarTreeNode& row)
{
    const auto key = branchKey(row);
    const bool fallback = row.data(SidebarItem::KindRole).toInt() == SidebarItem::Category
        && row.data(SidebarItem::CategoryCollapsedRole).toBool();
    return manager && !key.isEmpty() ? manager->sidebarBranchCollapsed(key, fallback) : fallback;
}

void SidebarChannelSources::saveBranchCollapsed(AccountManager* manager, SidebarTreeNode& row, bool collapsed)
{
    const auto key = branchKey(row);
    if (key.isEmpty())
        return;
    if (manager)
        manager->setSidebarBranchCollapsed(key, collapsed);
    row.setData(SidebarItem::CategoryCollapsedRole, collapsed);
}

SidebarChannelSources::SidebarChannelSources(QObject* parent) : QObject(parent) {}

SidebarChannelSources::~SidebarChannelSources()
{
    for (const QString& id : _sources.keys())
        detach(id, false);
}

QSet<QString> SidebarChannelSources::ids() const
{
    QSet<QString> result;
    for (auto it = _sources.cbegin(); it != _sources.cend(); ++it)
        result.insert(it.key());
    return result;
}

Account* SidebarChannelSources::account(const QString& id) const
{
    const auto it = _sources.constFind(id);
    return it == _sources.cend() ? nullptr : it->account.data();
}

Backend* SidebarChannelSources::backend(const QString& id) const
{
    const auto it = _sources.constFind(id);
    return it == _sources.cend() ? nullptr : it->backend.data();
}

QString SidebarChannelSources::accountId(const Backend* session) const
{
    if (!session)
        return {};
    for (auto it = _sources.cbegin(); it != _sources.cend(); ++it)
        if (it->backend == session)
            return it.key();
    return {};
}

void SidebarChannelSources::setThreadTreesEnabled(bool enabled)
{
    if (threadTreesEnabled_ == enabled) return;
    threadTreesEnabled_ = enabled;
    for (auto& source : _sources)
        observeThreads(source, enabled);
}

void SidebarChannelSources::observeThreads(Source& source, bool enabled)
{
    if (!source.account || enabled == bool(source.threadContext)) return;
    auto& account = *source.account;
    if (!enabled) {
        delete source.threadContext;
        source.threadContext = nullptr;
        account.following().setThreadTreeEnabled(false);
        return;
    }
    const auto id = account.id();
    auto* context = source.threadContext = new QObject(source.context);
    account.following().setThreadTreeEnabled(true);
#ifdef MATTERLEAST_HAS_DIRECTORY
    const auto watchNames = [this, id, context](Backend* session) {
        if (auto* directory = ActiveDirectory::forSession(session))
            connect(directory, &ActiveDirectory::changed, context, [this, id, session] {
                if (backend(id) == session) emit threadAuthorNamesChanged();
            });
    };
    watchNames(account.backend());
    connect(&account, &Account::sessionChanged, context, watchNames);
#endif
    connect(&account, &Account::threadModeChanged, context, [this, id](const QString&) {
        emit threadProjectionChanged(id, {}, false, false);
    });
    connect(&account.following(), &FollowingModel::changed, context,
            [this, id](const QString& channel) {
        if (!channel.isEmpty()) emit threadProjectionChanged(id, {channel}, false, false);
    });
    connect(&account.following(), &FollowingModel::threadSnapshotReady, context,
            [this, id](const QSet<QString>& channels) {
        if (!channels.isEmpty()) emit threadProjectionChanged(id, channels, false, false);
        emit threadSnapshotReady(id);
    });
    connect(&account.following(), &FollowingModel::treeHistoryChanged, context,
            [this, id](const QSet<QString>& channels, bool failed) {
        emit threadProjectionChanged(id, channels, true, failed);
    });
}

bool SidebarChannelSources::admitAccount(Account& account)
{
    const QString id = account.id();
    if (id.isEmpty())
        return false;
    auto it = _sources.find(id);
    if (it != _sources.end())
        return it->account == &account;
    Source source;
    source.account = &account;
    source.context = new QObject(this);
    it = _sources.insert(id, source);
    auto* context = it->context;
    connect(&account, &QObject::destroyed, context, [this, id] {
        detach(id, false);
        emit accountRemoved(id);
    });
    connect(&account, &Account::sidebarSnapshotChanged, context, [this, id] {
        emit catalogReady(id);
    });
    connect(&account, &Account::savedSearchesChanged, context, [this, id] {
        const auto* owner = this->account(id);
        if (!owner)
            return;
        QStringList teamIds;
        for (const auto& entry : owner->storage()->teams)
            if (!entry.second.delete_at)
                teamIds.append(entry.first);
        for (const auto& teamId : teamIds)
            emit categoriesChanged(id, teamId);
    });
    auto& sidebar = account.conversations();
    if (threadTreesEnabled_) observeThreads(*it, true);
    connect(&account.drafts(), &DraftService::draftsChanged, context,
        [this, id] {
            if (auto* owner = this->account(id))
                emit draftCountChanged(id, owner->drafts().draftCount());
        });
    connect(&sidebar, &ConversationsManager::categoriesChanged, context,
        [this, id](const QString& teamId) {
            emit categoriesChanged(id, teamId);
            emit directConversationsChanged(id);
        });
    connect(&sidebar, &ConversationsManager::channelMutedChanged, context,
        [this, id](const QString& channelId, bool muted) {
            emit channelMutedChanged(id, channelId, muted);
        });
    connect(&sidebar, &ConversationsManager::channelMentionedChanged, context,
        [this, id](const QString& channelId, bool mentioned) {
            emit channelMentionedChanged(id, channelId, mentioned);
        });
    connect(&sidebar, &ConversationsManager::channelActivityChanged, context,
        [this, id](const QString& channelId) {
            const auto* owner = this->account(id);
            const auto* channel = owner ? owner->storage()->getChannelById(channelId) : nullptr;
            const bool direct = !channel || channel->type == BackendChannel::directChannel
                || channel->type == BackendChannel::groupChannel;
            emit channelActivityChanged(id, channelId);
            if (direct)
                emit directConversationsChanged(id);
        });
    connect(&sidebar, &ConversationsManager::channelActivityReset, context,
        [this, id] {
            emit channelActivityReset(id);
            emit directConversationsChanged(id);
        });
    connect(&sidebar, &ConversationsManager::conversationSearchChanged, context,
        [this, id] { emit conversationSearchChanged(id); });
    connect(&account.emojiRegistry(), &EmojiRegistry::customEmojiAdded, context,
        [this, id](const QString& name) { emit customEmojiAdded(id, name); });

    return true;
}

bool SidebarChannelSources::watchAccount(Account& owner)
{
    if (!admitAccount(owner))
        return false;
    const QString id = owner.id();
    auto it = _sources.find(id);
    if (it->watched)
        return true;
    it->watched = true;
    connect(&owner.following(), &FollowingModel::changed, it->context,
        [this, id] { emit followingChanged(id); });
    connect(&owner, &Account::sessionChanged, it->context,
        [this, id](Backend* session) {
            auto* owner = account(id);
            if (!owner)
                return;
            detach(id, true);
            if (session && attach(*owner, *session))
                owner->following().ensureThreadsFresh();
            emit sessionChanged(id);
        });
    if (auto* session = owner.backend()) {
        if (attach(owner, *session))
            owner.following().ensureThreadsFresh();
    }
    return true;
}

bool SidebarChannelSources::attach(Account& account, Backend& session)
{
    const QString id = account.id();
    if (account.backend() != &session)
        return false;
    const QString existingId = accountId(&session);
    if (!existingId.isEmpty() && existingId != id)
        return false;
    if (!admitAccount(account))
        return false;
    auto it = _sources.find(id);
    if (it->backend && it->backend != &session)
        return false;
    if (it->backend == &session && it->sessionContext)
        return true;

    delete it->sessionContext;
    it->teams.clear();
    it->backend = &session;
    auto* context = new QObject(it->context);
    it->sessionContext = context;
    const QPointer<Backend> guard(&session);
    const auto ready = [this, id, guard] {
        if (guard && backend(id) == guard.data())
            emit catalogReady(id);
    };
    const auto directsChanged = [this, id, guard] {
        if (guard && backend(id) == guard.data())
            emit directConversationsChanged(id);
    };
    const auto postActivity = [this, id, guard](BackendChannel& channel) {
        if (guard && backend(id) == guard.data())
            emit channelPostActivity(id, channel.id);
    };
    connect(&session, &Backend::onNewPost, context, postActivity);
    connect(&session, &Backend::localPostAccepted, context, postActivity);
    connect(&session, &Backend::onAllTeamChannelsPopulated, context, ready);
    connect(&UserProfileService::instance(session), &UserProfileService::profileResolved,
        context, [this, id, guard](const QString& userId) {
            if (guard && backend(id) == guard.data())
                emit profileResolved(id, userId);
        });
    connect(&session.getStorage().directChannels, &BackendDirectChannelsTeam::onNewChannel,
            context, directsChanged);
    connect(&session.getStorage().groupChannels, &BackendDirectChannelsTeam::onNewChannel,
            context, directsChanged);
    // The presenter explicitly retires the session when navigation detaches.
    // End its subscriptions at transport retirement even if that callback is late.
    connect(&session, &Backend::sessionEnding, context, [this, id, guard] {
        if (guard && backend(id) == guard.data()) {
            // Keep the identity until the presenter processes detach.
            auto found = _sources.find(id);
            if (found != _sources.end()) {
                if (found->watched) {
                    detach(id, true);
                    emit sessionChanged(id);
                } else {
                    delete found->sessionContext;
                    found->sessionContext = nullptr;
                    found->teams.clear();
                }
            }
        }
    });
    if (it->watched) {
        connect(&session, &QObject::destroyed, context, [this, id] {
            detach(id, true);
            emit sessionChanged(id);
        });
    }
    return true;
}

void SidebarChannelSources::detach(const QString& id, bool retainAccount)
{
    auto it = _sources.find(id);
    if (it == _sources.end())
        return;
    if (retainAccount && it->account) {
        delete it->sessionContext;
        it->sessionContext = nullptr;
        it->teams.clear();
        it->backend.clear();
        return;
    }
    if (it->threadContext) observeThreads(*it, false);
    auto* context = it->context;
    _sources.erase(it);
    delete context;
}

void SidebarChannelSources::observeTeam(const QString& id, BackendTeam& team)
{
    auto it = _sources.find(id);
    if (it == _sources.end() || !it->sessionContext)
        return;
    const QString teamId = team.id;
    if (it->teams.value(teamId) == &team)
        return;
    if (auto* old = it->teams.value(teamId).data())
        disconnect(old, nullptr, it->sessionContext, nullptr);
    it->teams.insert(teamId, &team);
    const QPointer<BackendTeam> guard(&team);
    const auto active = [this, id, teamId, guard] {
        const auto current = _sources.constFind(id);
        return guard && current != _sources.cend()
            && current->sessionContext && current->teams.value(teamId) == guard;
    };
    connect(&team, &BackendTeam::onNewChannel, it->sessionContext,
        [this, id, teamId, active] {
            if (active())
                emit teamMembershipChanged(id, teamId);
        });
    connect(&team, &BackendTeam::onLeave, it->sessionContext,
        [this, id, teamId, active] {
            if (active())
                emit teamLeft(id, teamId);
        });
}

void SidebarChannelSources::forgetTeam(const QString& id, const QString& teamId)
{
    auto it = _sources.find(id);
    if (it == _sources.end())
        return;
    const auto team = it->teams.take(teamId);
    if (team && it->sessionContext)
        disconnect(team.data(), nullptr, it->sessionContext, nullptr);
}

void SidebarChannelSources::observeChannel(const QString& id, BackendChannel& channel)
{
    auto it = _sources.find(id);
    if (it == _sources.end() || !it->account
        || it->account->storage() != &channel.storage)
        return;
    if (channel.type == BackendChannel::groupChannel)
        ensureGroupChannelDisplayName(id, channel.id);
    if (it->channels.contains(&channel)) {
        observeDirectUser(id, channel);
        return;
    }
    it->channels.insert(&channel);
    auto* context = it->context;
    const QString channelId = channel.id;
    const QPointer<BackendChannel> guard(&channel);
    connect(&channel, &BackendChannel::onUpdated, context, [this, id, channelId, guard] {
        const auto current = _sources.constFind(id);
        if (guard && current != _sources.cend() && current->account
            && current->account->storage()->getChannelById(channelId) == guard.data())
            emit channelChanged(id, channelId);
    });
    connect(&channel, &BackendChannel::onLeave, context, [this, id, channelId, guard] {
        const auto current = _sources.constFind(id);
        if (!guard || current == _sources.cend() || !current->account)
            return;
        const auto* live = current->account->storage()->getChannelById(channelId);
        if (!live || live == guard.data())
            emit channelLeft(id, channelId);
    });
    connect(&channel, &QObject::destroyed, context, [this, id, key = &channel] {
        auto current = _sources.find(id);
        if (current != _sources.end())
            current->channels.remove(key);
    });
    observeDirectUser(id, channel);
}

void SidebarChannelSources::observeDirectUser(const QString& id, const BackendChannel& channel)
{
    if (channel.type != BackendChannel::directChannel)
        return;
    auto* owner = account(id);
    auto* user = owner ? owner->storage()->getUserById(channel.name) : nullptr;
    const auto source = _sources.constFind(id);
    auto* session = source != _sources.cend() && source->sessionContext
        ? source->backend.data() : nullptr;
    if (session && (!owner || owner->backend() != session || !session->loggedIn()))
        session = nullptr;
    if (!user) {
        if (session)
            UserProfileService::instance(*session).ensureUser(channel.name);
        return;
    }
    if (observeUser(id, *user) && session && user->status.isEmpty())
        UserProfileService::instance(*session).ensureStatuses({user->id});
}

bool SidebarChannelSources::observeUser(const QString& id, BackendUser& user)
{
    auto it = _sources.find(id);
    if (it == _sources.end() || !it->account
        || it->account->storage()->getUserById(user.id) != &user
        || it->users.value(user.id) == &user)
        return false;
    if (auto* old = it->users.value(user.id).data())
        disconnect(old, nullptr, it->context, nullptr);
    const QString userId = user.id;
    it->users.insert(userId, &user);
    auto* context = it->context;
    const QPointer<BackendUser> guard(&user);
    const auto active = [this, id, userId, guard] {
        const auto current = _sources.constFind(id);
        return guard && current != _sources.cend() && current->account
            && current->account->storage()->getUserById(userId) == guard.data();
    };
    connect(&user, &BackendUser::onStatusChanged, context, [this, id, userId, active] {
        if (active())
            emit userPresenceChanged(id, userId);
    });
    connect(&user, &BackendUser::onAvatarChanged, context, [this, id, userId, active] {
        if (active())
            emit userAvatarChanged(id, userId);
    });
    connect(&user, &BackendUser::onCustomStatusChanged, context, [this, id, userId, active] {
        if (active())
            emit userCustomStatusChanged(id, userId);
    });
    connect(&user, &QObject::destroyed, context, [this, id, userId] {
        auto current = _sources.find(id);
        if (current != _sources.end() && !current->users.value(userId))
            current->users.remove(userId);
    });
    return true;
}

QStringList SidebarChannelSources::observedUserIds(const QString& id) const
{
    const auto it = _sources.constFind(id);
    return it == _sources.cend() ? QStringList{} : it->users.keys();
}

void SidebarChannelSources::refreshPersonalRows(SidebarTreeModel& model, const QString& id)
{
    auto* owner = account(id);
    const auto* self = owner ? owner->storage()->loginUser : nullptr;
    if (!self)
        return;
    const auto* channel = owner->storage()->getDirectChannelByUserId(self->id);
    for (auto it = model.teamRows().cbegin(); it != model.teamRows().cend(); ++it) {
        if (it.key().first != id || !it.value())
            continue;
        if (auto* row = sidebarPersonalRow(*it.value())) {
            applySidebarUserData(*row, userData(self));
            row->setData(SidebarItem::ChannelIdRole, channel ? channel->id : QString());
        }
    }
}

void SidebarChannelSources::updateUserData(SidebarTreeModel& model, const QString& id,
                                           const QString& userId)
{
    auto* owner = account(id);
    auto* user = owner ? owner->storage()->getUserById(userId) : nullptr;
    if (!user)
        return;
    if (owner->storage()->loginUser == user)
        refreshPersonalRows(model, id);
    if (const auto* channel = owner->storage()->getDirectChannelByUserId(userId)) {
        const auto data = userData(user);
        for (auto* row : model.channelRows().value({id, channel->id}))
            applySidebarUserData(*row, data);
    }
}

void SidebarChannelSources::refreshTeam(const QString& id, const QString& teamId)
{
    const auto it = _sources.constFind(id);
    if (it == _sources.cend() || !it->sessionContext || !it->account || !it->backend
        || it->account->backend() != it->backend.data())
        return;
    if (auto* team = it->account->storage()->getTeamById(teamId))
        it->account->conversations().retrieveCategories(*team);
    // Successful retrieval publishes categoriesChanged; there is no second
    // per-view reconciliation callback.
}

void SidebarChannelSources::bindUserData(SidebarTreeModel& model)
{
    const auto update = [this, &model](const QString& id, const QString& userId) {
        updateUserData(model, id, userId);
    };
    connect(this, &SidebarChannelSources::userPresenceChanged, &model, update);
    connect(this, &SidebarChannelSources::userCustomStatusChanged, &model, update);
    connect(this, &SidebarChannelSources::profileResolved, &model,
        [this, &model](const QString& id, const QString& userId) {
            auto* owner = account(id);
            auto* channel = owner ? owner->storage()->getDirectChannelByUserId(userId) : nullptr;
            if (!channel || !model.channelRows().contains({id, channel->id}))
                return;
            observeDirectUser(id, *channel);
            updateUserData(model, id, userId);
        });
    connect(this, &SidebarChannelSources::directConversationsChanged, &model,
        [this, &model](const QString& id) { refreshPersonalRows(model, id); });
}

void SidebarChannelSources::bindActivity(SidebarTreeModel& model)
{
    bindUserData(model);
    connect(this, &SidebarChannelSources::draftCountChanged, &model,
        [&model](const QString& id, int count) {
            for (auto it = model.teamRows().cbegin(); it != model.teamRows().cend(); ++it) {
                if (it.key().first != id || !it.value())
                    continue;
                if (auto* row = sidebarDraftsRow(*it.value()))
                    row->setData(SidebarItem::DraftCountRole, count);
            }
        });
    connect(this, &SidebarChannelSources::channelChanged, &model,
        [this, &model](const QString& id, const QString& channelId) {
            auto* owner = account(id);
            const auto* channel = owner ? owner->storage()->getChannelById(channelId) : nullptr;
            if (!channel)
                return;
            observeDirectUser(id, *channel);
            const auto data = channelData(*channel, owner->conversations());
            for (auto* row : model.channelRows().value({id, channelId}))
                applySidebarChannelData(*row, data);
        });
    connect(this, &SidebarChannelSources::channelMutedChanged, &model,
        [&model](const QString& id, const QString& channelId, bool muted) {
            model.setChannelRole({id, channelId}, SidebarItem::MutedRole, muted);
        });
    connect(this, &SidebarChannelSources::channelMentionedChanged, &model,
        [&model](const QString& id, const QString& channelId, bool mentioned) {
            model.setChannelRole({id, channelId}, SidebarItem::MentionedRole, mentioned);
        });
    connect(this, &SidebarChannelSources::channelActivityChanged, &model,
        [this, &model](const QString& id, const QString& channelId) {
            const auto it = _sources.constFind(id);
            auto* account = it != _sources.cend() ? it->account.data() : nullptr;
            if (!account)
                return;
            if (const auto* channel = account->storage()->getChannelById(channelId)) {
                const auto& sidebar = account->conversations();
                model.setChannelRole({id, channelId}, SidebarItem::UnreadRole, sidebar.isChannelUnread(*channel));
                model.setChannelRole({id, channelId}, SidebarItem::UnreadMentionCountRole,
                                     qulonglong(sidebar.unreadMentionCount(channelId)));
            }
        });
    connect(this, &SidebarChannelSources::channelActivityReset, &model,
        [this, &model](const QString& id) {
            const auto it = _sources.constFind(id);
            auto* account = it != _sources.cend() ? it->account.data() : nullptr;
            if (!account)
                return;
            auto& sidebar = account->conversations();
            const auto keys = model.channelRows().keys();
            for (const auto& key : keys) {
                if (key.first != id)
                    continue;
                if (const auto* channel = account->storage()->getChannelById(key.second)) {
                    model.setChannelRole(key, SidebarItem::UnreadRole, sidebar.isChannelUnread(*channel));
                    model.setChannelRole(key, SidebarItem::MentionedRole, sidebar.hasUnreadMention(key.second));
                    model.setChannelRole(key, SidebarItem::UnreadMentionCountRole,
                                         qulonglong(sidebar.unreadMentionCount(key.second)));
                }
            }
        });
}

void SidebarChannelSources::ensureGroupChannelDisplayName(const QString& id, const QString& channelId)
{
    const auto it = _sources.constFind(id);
    auto* session = it != _sources.cend() && it->sessionContext ? it->backend.data() : nullptr;
    auto* channel = session && !channelId.isEmpty()
        ? session->getStorage().getChannelById(channelId) : nullptr;
    if (!channel || channel->type != BackendChannel::groupChannel)
        return;

    if (auto* owner = account(id); owner && owner->backend() == session && session->loggedIn())
        UserProfileService::instance(*session).ensureSidebarGroupDisplayName(*channel);
}

SidebarUserData SidebarChannelSources::userData(const BackendUser* user)
{
    return user ? SidebarUserData{user->id, user->status,
        UserCustomStatus::name(*user), UserCustomStatus::text(*user)} : SidebarUserData{};
}

SidebarChannelData SidebarChannelSources::channelData(const BackendChannel& channel,
                                               ConversationsManager& sidebar)
{
    SidebarChannelData data;
    data.label = channel.display_name;
    data.type = channel.type;
    data.muted = sidebar.isChannelMuted(channel);
    data.unread = sidebar.isChannelUnread(channel);
    data.mentioned = sidebar.hasUnreadMention(channel.id);
    data.unreadMentions = sidebar.unreadMentionCount(channel.id);
    if (channel.type == BackendChannel::directChannel) {
        data.user = userData(channel.storage.getUserById(channel.name));
        data.user.id = channel.name;
    }
    return data;
}


static SidebarTeamProjection projectTeamChannels(Account& account, const SidebarTeamState& state,
                                                  bool merged, const BackendChannel* current,
                                                  const QSet<QString>& extra)
{
    auto& sidebar = account.conversations();
    auto& storage = *account.storage();
    if (current && &current->storage != &storage)
        current = nullptr;
    const auto* personal = storage.sidebarPersonalChannel();
    return projectSidebarTeam(
        state, merged, sidebar.conversationSearchActive(),
        personal ? personal->id : QString(),
        [&](const SidebarCategory& category, bool applySearch) {
            auto ids = sidebar.visibleChannelIds(category, applySearch, current);
            if (!extra.isEmpty() && category.type == "direct_messages"
                && !(applySearch && sidebar.conversationSearchActive())) {
                for (const auto& id : extra)
                    if (category.channelIds.contains(id) && !ids.contains(id))
                        ids.append(id);
            }
            return ids;
        },
        [&storage](const QString& id) {
            const auto* channel = storage.getChannelById(id);
            return channel && (channel->type == BackendChannel::directChannel
                               || channel->type == BackendChannel::groupChannel);
        });
}

void SidebarChannelSources::reconcileDirectCategories(const QString& accountId,
                                                      SidebarTreeModel& model,
                                                      const BackendChannel* current)
{
    auto* owner = account(accountId);
    if (!owner || owner->conversations().conversationSearchActive())
        return;
    SidebarTeamReconcileInput input;
    input.channel = [this, owner, &accountId](const QString& id) -> std::optional<SidebarChannelData> {
        auto* channel = owner->storage()->getChannelById(id);
        if (!channel)
            return std::nullopt;
        observeChannel(accountId, *channel);
        return channelData(*channel, owner->conversations());
    };
    const auto& teams = model.teamRows();
    for (auto it = teams.cbegin(); it != teams.cend(); ++it) {
        if (it.key().first != accountId || !it.value())
            continue;
        const auto* state = owner->conversations().teamState(it.key().second);
        const auto* direct = state ? state->categoryByType(QStringLiteral("direct_messages")) : nullptr;
        if (!direct)
            continue;
        for (int i = 0; i < it.value()->childCount(); ++i) {
            auto* row = it.value()->childNode(i);
            if (row->data(SidebarItem::KindRole).toInt() != SidebarItem::Category
                || row->data(SidebarItem::IdRole).toString() != direct->id)
                continue;
            // Only Favorites can suppress a direct occurrence in a single account.
            SidebarTeamState subset = *state;
            subset.order.clear();
            subset.order.append(direct->id);
            if (const auto* favorites = state->categoryByType(QStringLiteral("favorites"));
                favorites && state->order.contains(favorites->id))
                subset.order.append(favorites->id);
            const auto projection = projectTeamChannels(*owner, subset, false, current, threadParents.value(accountId));
            reconcileSidebarDirectCategory(*row, projection.channelIds.value(direct->id), input);
            break;
        }
    }
}

SidebarTeamReconcileResult SidebarChannelSources::reconcileTeam(
    const QString& accountId, SidebarTreeNode& team, const SidebarTeamState& state,
    bool merged, const BackendChannel* current, const QHash<int, QString>& destinationLabels,
    const AccountManager* manager)
{
    auto* owner = account(accountId);
    if (!owner || team.data(SidebarItem::AccountIdRole).toString() != accountId)
        return {};
    auto& storage = *owner->storage();
    auto& sidebar = owner->conversations();
    const auto* personal = storage.sidebarPersonalChannel();
    const auto projection = projectTeamChannels(*owner, state, merged, current, threadParents.value(accountId));
    SidebarTeamReconcileInput input;
    input.destinationLabels = destinationLabels;
    if (manager) {
        // Publish the active view's effective value once, including offline overrides.
        input.categoryCollapsed = [manager](const SidebarTreeNode& row, bool fallback) {
            return manager->sidebarBranchCollapsed(branchKey(row), fallback);
        };
    }
    input.draftCount = owner->drafts().draftCount();
    for (const auto& search : owner->savedSearches())
        if (search.teamId.isEmpty() || search.teamId == team.data(SidebarItem::TeamIdRole).toString())
            input.savedSearches.append(qMakePair(search.id, search.name));
    input.personalChannelId = personal ? personal->id : QString();
    input.personalChannelType = BackendChannel::directChannel;
    if (storage.loginUser) {
        observeUser(accountId, *storage.loginUser);
        input.personalUser = userData(storage.loginUser);
    }
    input.channel = [this, &storage, &sidebar, &accountId](const QString& channelId) -> std::optional<SidebarChannelData> {
        if (auto* channel = storage.getChannelById(channelId)) {
            observeChannel(accountId, *channel);
            return channelData(*channel, sidebar);
        }
        return std::nullopt;
    };
    auto changes = reconcileSidebarTeam(team, state, projection, input);
    return changes;
}

SidebarTeamReconcileResult SidebarChannelSources::reconcileMerged(
    SidebarTreeNode& root, const QStringList& accountIds, bool alphabetical,
    const BackendChannel* current,
    const std::function<bool(const QString&, const QString&)>& alreadyShown)
{
    QVector<SidebarMergedConversation> desired;
    for (const QString& id : accountIds) {
        auto* owner = account(id);
        if (!owner)
            continue;
        auto& storage = *owner->storage();
        auto& sidebar = owner->conversations();
        const auto* retained = current && &current->storage == &storage ? current : nullptr;
        auto ids = sidebar.visibleDirectConversationIds(retained);
        if (!threadParents.isEmpty() && !sidebar.conversationSearchActive()) {
            for (const auto& extra : threadParents.value(id))
                if (!ids.contains(extra)) ids.append(extra);
        }
        for (const QString& channelId : std::as_const(ids)) {
            if (alreadyShown && !sidebar.conversationSearchActive() && alreadyShown(id, channelId))
                continue;
            auto* channel = storage.getChannelById(channelId);
            if (!channel)
                continue;
            observeChannel(id, *channel);
            const quint64 recentAt = std::max<quint64>(
                std::max<quint64>(channel->last_post_at, channel->create_at),
                sidebar.channelRecentTime(*channel));
            desired.push_back({id, channelId, recentAt, channelData(*channel, sidebar)});
        }
    }
    auto changes = reconcileSidebarMergedConversations(root, std::move(desired), alphabetical);
    return changes;
}

SidebarTreeNode* SidebarChannelSources::insertChannel(
    const QString& accountId, const QString& teamId, SidebarTreeNode& parent, BackendChannel& channel)
{
    auto* owner = account(accountId);
    if (!owner || owner->storage() != &channel.storage)
        return nullptr;
    if (teamId.isEmpty() && channel.type != BackendChannel::directChannel
        && channel.type != BackendChannel::groupChannel)
        return nullptr;
    auto* row = insertSidebarChannel(parent, accountId, teamId, channel.id,
                                     channelData(channel, owner->conversations()));
    observeChannel(accountId, channel);
    return row;
}

} // namespace Mattermost
