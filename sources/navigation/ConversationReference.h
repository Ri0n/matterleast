#pragma once

#include <QString>

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "backend/types/BackendTeam.h"
#include "navigation/MattermostUrlRouter.h"
#include "chat-area/post/PostPermalinkService.h"

namespace Mattermost::ConversationReference {

/** Mattermost's compact, composer-friendly reference for a conversation. */
inline QString copyText(Backend& backend, const BackendChannel& channel)
{
    if (channel.type == BackendChannel::directChannel) {
        if (const BackendUser* user = backend.getStorage().getUserById(channel.name);
            user && !user->username.isEmpty()) {
            return QLatin1Char('@') + user->username;
        }
        return {};
    }

    if ((channel.type == BackendChannel::publicChannel
         || channel.type == BackendChannel::privateChannel)
        && !channel.name.isEmpty()) {
        return QLatin1Char('~') + channel.name;
    }

    // Mattermost has no equivalent compact @/~ reference for a group DM.
    return {};
}

/** Browser link for a conversation, using its real or preferred team. */
inline QString webUrl(Backend& backend, const BackendChannel& channel,
                      const QString& preferredTeamId = {})
{
    const BackendTeam* team = channel.team;
    if (!team) {
        team = channel.storage.getTeamById(preferredTeamId);
    }
    if (!team) {
        return {};
    }

    MattermostUrlRoute::Kind routeKind = MattermostUrlRoute::Kind::LocalOther;
    QString target;
    switch (channel.type) {
    case BackendChannel::publicChannel:
    case BackendChannel::privateChannel:
        routeKind = MattermostUrlRoute::Kind::Channel;
        target = channel.name;
        break;
    case BackendChannel::directChannel:
        routeKind = MattermostUrlRoute::Kind::DirectMessage;
        if (const BackendUser* peer = backend.getStorage().getUserById(channel.name)) {
            target = peer->username;
        }
        break;
    case BackendChannel::groupChannel:
        routeKind = MattermostUrlRoute::Kind::GroupMessage;
        target = channel.name;
        break;
    default:
        return {};
    }

    const QString path =
        MattermostUrlRouter::conversationPath(routeKind, team->name, target);
    if (path.isEmpty()) {
        return {};
    }
    QString base = backend.networkSession().host();
    while (base.endsWith(QLatin1Char('/'))) {
        base.chop(1);
    }
    return base.isEmpty() ? QString() : base + path;
}

// A thread is identified by its root post, not its parent conversation.
// No team context or cached root post is required for its redirect link.
inline QString destinationWebUrl(Backend& backend, const BackendChannel& channel,
                                 const QString& preferredTeamId, const QString& rootId)
{
    return rootId.isEmpty() ? webUrl(backend, channel, preferredTeamId)
                            : PostPermalinkService::redirectPermalink(backend, rootId);
}

/**
 * Canonical value for Mattermost's `in:` message-search modifier.
 *
 * Keep this aligned with PostCollectionView's existing search completion:
 * named channels use their URL name; DM/GM conversations use their channel ID.
 */
inline QString searchScope(const BackendChannel& channel)
{
    const bool namedChannel = channel.type == BackendChannel::publicChannel
        || channel.type == BackendChannel::privateChannel;
    if (namedChannel && !channel.name.isEmpty()) {
        return channel.name;
    }
    return channel.id;
}

inline QString searchTerms(const BackendChannel& channel)
{
    const QString scope = searchScope(channel);
    return scope.isEmpty() ? QString()
                           : QStringLiteral("in:") + scope + QLatin1Char(' ');
}

} // namespace Mattermost::ConversationReference
