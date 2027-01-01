#pragma once

#include "navigation/ViewNavigationSession.h"

namespace Mattermost::Test {

// Seed a tab through the same snapshot boundary used by the desktop presenter.
inline bool appendViewTab(ViewNavigationSession& session,
                          const ViewNavigationSession::Location& location,
                          const QString& title = {}, bool pinned = false)
{
    auto state = session.snapshot();
    if (state.current.valid())
        state.back.append(state.current);
    state.current = location;
    state.activeTab = state.tabs.size();
    state.tabs.append(NavigationTabsModel::Entry{
        location.channelId, location.rootId, location.postId, title,
        pinned, location.accountId, location.viewportAnchor, {}});
    return session.restoreSnapshot(state);
}

} // namespace Mattermost::Test
