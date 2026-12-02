#include "SidebarChannelSources.h"

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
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

bool SidebarChannelSources::attach(Account& account, Backend& session)
{
    const QString id = account.id();
    if (id.isEmpty() || account.backend() != &session)
        return false;
    const QString existingId = accountId(&session);
    if (!existingId.isEmpty() && existingId != id)
        return false;
    auto it = _sources.find(id);
    if (it != _sources.end()) {
        if (it->account != &account || (it->backend && it->backend != &session))
            return false;
        if (it->backend == &session && it->sessionContext)
            return true;
    } else {
        Source source;
        source.account = &account;
        source.context = new QObject(this);
        it = _sources.insert(id, source);
        auto* context = it->context;
        connect(&account, &QObject::destroyed, context, [this, id] { detach(id, false); });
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
    }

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
                delete found->sessionContext;
                found->sessionContext = nullptr;
                found->teams.clear();
            }
        }
    });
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
        if (guard)
            emit channelLeft(id, channelId);
    });
    connect(&channel, &QObject::destroyed, context, [this, id, key = &channel] {
        auto current = _sources.find(id);
        if (current != _sources.end())
            current->channels.remove(key);
    });
}

} // namespace Mattermost
