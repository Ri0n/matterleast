#pragma once

#include <functional>

#include <QSet>

#include "backend/SidebarTeamState.h"

namespace Mattermost {

// Transient projection of canonical category membership. No widget, session,
// storage pointer, or subscription is retained. Consumers decide how to apply
// it incrementally and how to present the local virtual destinations.
struct SidebarTeamProjection {
    QStringList categoryOrder;
    QMap<QString, QStringList> channelIds;
    QMap<QString, QSet<QString>> searchMatches;
};

using SidebarVisibleChannels = std::function<QStringList(const SidebarCategory&, bool applySearch)>;

SidebarTeamProjection projectSidebarTeam(
    const SidebarTeamState& state, bool merged, bool searching,
    const QString& personalChannelId, const SidebarVisibleChannels& visibleChannels,
    const std::function<bool(const QString&)>& isDirectConversation);

} // namespace Mattermost
