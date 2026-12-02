#include "SidebarChannelSources.h"
#include "SidebarTreeModel.h"
#include "SidebarItem.h"

#include <algorithm>
#include <utility>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendUser.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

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
    auto& sidebar = account.conversations();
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
            emit channelActivityChanged(id, channelId);
            emit directConversationsChanged(id);
        });
    connect(&sidebar, &ConversationsManager::channelActivityReset, context,
        [this, id] {
            emit channelActivityReset(id);
            emit directConversationsChanged(id);
        });
    connect(&sidebar, &ConversationsManager::conversationSearchChanged, context,
        [this, id] { emit directConversationsChanged(id); });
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
        || it->account->storage() != &channel.storage || it->channels.contains(&channel))
        return;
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
    if (!user || !observeUser(id, *user))
        return;
    const auto source = _sources.constFind(id);
    auto* session = source != _sources.cend() && source->sessionContext
        ? source->backend.data() : nullptr;
    if (session && owner->backend() == session && session->loggedIn() && user->status.isEmpty())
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
    const auto visuals = [this, id, userId, active] {
        if (active())
            emit userVisualsChanged(id, userId);
    };
    connect(&user, &BackendUser::onStatusChanged, context, visuals);
    connect(&user, &BackendUser::onAvatarChanged, context, visuals);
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
            row->setData(SidebarItem::PresenceRole, self->status);
            row->setData(SidebarItem::ChannelIdRole, channel ? channel->id : QString());
        }
    }
}

void SidebarChannelSources::updatePresence(SidebarTreeModel& model, const QString& id,
                                           const QString& userId)
{
    auto* owner = account(id);
    auto* user = owner ? owner->storage()->getUserById(userId) : nullptr;
    if (!user)
        return;
    if (owner->storage()->loginUser == user)
        refreshPersonalRows(model, id);
    if (const auto* channel = owner->storage()->getDirectChannelByUserId(userId))
        model.setChannelRole({id, channel->id}, SidebarItem::PresenceRole, user->status);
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

void SidebarChannelSources::bindActivity(SidebarTreeModel& model)
{
    connect(this, &SidebarChannelSources::userVisualsChanged, &model,
        [this, &model](const QString& id, const QString& userId) {
            updatePresence(model, id, userId);
        });
    connect(this, &SidebarChannelSources::profileResolved, &model,
        [this, &model](const QString& id, const QString& userId) {
            auto* owner = account(id);
            auto* channel = owner ? owner->storage()->getDirectChannelByUserId(userId) : nullptr;
            if (!channel || !model.channelRows().contains({id, channel->id}))
                return;
            observeDirectUser(id, *channel);
            updatePresence(model, id, userId);
        });
    connect(this, &SidebarChannelSources::directConversationsChanged, &model,
        [this, &model](const QString& id) { refreshPersonalRows(model, id); });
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
            if (const auto* channel = account->storage()->getChannelById(channelId))
                model.setChannelRole({id, channelId}, SidebarItem::UnreadRole,
                                     account->conversations().isChannelUnread(*channel));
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

    const QPointer<SidebarChannelSources> self(this);
    const QPointer<Backend> sessionGuard(session);
    const QPointer<BackendChannel> channelGuard(channel);
    UserProfileService::instance(*session).ensureGroupChannelMembers(
        *channel, [self, sessionGuard, channelGuard, id, channelId] {
            if (!self || !sessionGuard || !channelGuard
                || self->backend(id) != sessionGuard.data())
                return;
            const auto active = self->_sources.constFind(id);
            if (active == self->_sources.cend() || !active->sessionContext)
                return;
            auto* owner = self->account(id);
            if (owner && owner->backend() == sessionGuard.data()
                && owner->storage()->getChannelById(channelId) == channelGuard.data())
                emit self->channelChanged(id, channelId);
        });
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
    if (channel.type == BackendChannel::directChannel)
        if (const auto* user = channel.storage.getUserById(channel.name))
            data.presence = user->status;
    return data;
}


void SidebarChannelSources::observeCreatedRows(const SidebarTeamReconcileResult& changes)
{
    for (auto* row : changes.created) {
        if (row->data(SidebarItem::KindRole).toInt() != SidebarItem::Channel)
            continue;
        const QString id = row->data(SidebarItem::AccountIdRole).toString();
        if (auto* owner = account(id))
            if (auto* channel = owner->storage()->getChannelById(
                    row->data(SidebarItem::IdRole).toString()))
                observeChannel(id, *channel);
    }
}

SidebarTeamReconcileResult SidebarChannelSources::reconcileTeam(
    const QString& accountId, SidebarTreeNode& team, const SidebarTeamState& state,
    bool merged, const BackendChannel* current, const QHash<int, QString>& destinationLabels)
{
    auto* owner = account(accountId);
    if (!owner || team.data(SidebarItem::AccountIdRole).toString() != accountId)
        return {};
    auto& storage = *owner->storage();
    auto& sidebar = owner->conversations();
    if (current && &current->storage != &storage)
        current = nullptr;
    const auto* personal = storage.loginUser
        ? storage.getDirectChannelByUserId(storage.loginUser->id) : nullptr;
    const auto projection = projectSidebarTeam(
        state, merged, sidebar.conversationSearchActive(),
        personal ? personal->id : QString(),
        [&sidebar, current](const SidebarCategory& category, bool applySearch) {
            return sidebar.visibleChannelIds(category, applySearch, current);
        },
        [&storage](const QString& id) {
            const auto* channel = storage.getChannelById(id);
            return channel && (channel->type == BackendChannel::directChannel
                               || channel->type == BackendChannel::groupChannel);
        });
    SidebarTeamReconcileInput input;
    input.destinationLabels = destinationLabels;
    input.personalChannelId = personal ? personal->id : QString();
    input.personalChannelType = BackendChannel::directChannel;
    if (storage.loginUser) {
        observeUser(accountId, *storage.loginUser);
        input.personalPresence = storage.loginUser->status;
    }
    input.channel = [&storage, &sidebar](const QString& channelId) -> std::optional<SidebarChannelData> {
        if (const auto* channel = storage.getChannelById(channelId))
            return channelData(*channel, sidebar);
        return std::nullopt;
    };
    auto changes = reconcileSidebarTeam(team, state, projection, input);
    observeCreatedRows(changes);
    return changes;
}

SidebarTeamReconcileResult SidebarChannelSources::reconcileMerged(
    SidebarTreeNode& root, const QStringList& accountIds, bool alphabetical,
    const BackendChannel* current)
{
    QVector<SidebarMergedConversation> desired;
    for (const QString& id : accountIds) {
        auto* owner = account(id);
        if (!owner)
            continue;
        auto& storage = *owner->storage();
        auto& sidebar = owner->conversations();
        const auto* retained = current && &current->storage == &storage ? current : nullptr;
        for (const QString& channelId : sidebar.visibleDirectConversationIds(retained)) {
            const auto* channel = storage.getChannelById(channelId);
            if (!channel)
                continue;
            const quint64 recentAt = std::max<quint64>(
                std::max<quint64>(channel->last_post_at, channel->create_at),
                sidebar.channelRecentTime(*channel));
            desired.push_back({id, channelId, recentAt, channelData(*channel, sidebar)});
        }
    }
    auto changes = reconcileSidebarMergedConversations(root, std::move(desired), alphabetical);
    observeCreatedRows(changes);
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
