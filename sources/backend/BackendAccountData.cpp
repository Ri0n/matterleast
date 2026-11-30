#include "Backend.h"

#include "FollowingModel.h"
#include "DraftService.h"
#include "PendingPostService.h"
#include "SidebarService.h"
#include "UserProfileService.h"
#include "WebappPluginService.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"

namespace Mattermost {

void Backend::startAccountData()
{
    if (_accountDataStarted || !storage.loginUser || storage.loginUser->id.isEmpty())
        return;
    _accountDataStarted = true;
    // Attach durable account services before presentation subscribes. Only
    // process-restart recovery hands old outbox records to the draft store.
    if (_drafts && _drafts->initialized())
        _drafts->setBackend(this);
    PendingPostService::instance(*this);
    auto& sidebar = SidebarService::instance(*this);
    sidebar.invalidateCachedReads();
    UserProfileService::instance(*this).clear();
    auto& webappPlugins = WebappPluginService::instance(*this);
    webappPlugins.clear();
    webappPlugins.refresh();

    connect(&storage.directChannels, &BackendDirectChannelsTeam::onNewChannel,
            &sidebar, &SidebarService::admitStoredConversation, Qt::UniqueConnection);
    connect(&storage.groupChannels, &BackendDirectChannelsTeam::onNewChannel,
            &sidebar, &SidebarService::admitStoredConversation, Qt::UniqueConnection);
    connect(this, &Backend::onNewPost, this,
            [this](BackendChannel& channel, const BackendPost& post) {
        if (channel.type != BackendChannel::directChannel
            && channel.type != BackendChannel::groupChannel)
            return;
        auto& currentSidebar = SidebarService::instance(*this);
        currentSidebar.resurfaceDirectConversation(channel, post.create_at);
        currentSidebar.admitStoredConversation(channel);
    });
    connect(this, &Backend::onChannelViewed, this, [this](const BackendChannel& channel) {
        SidebarService::instance(*this).setChannelMentioned(channel.id, false);
    });
    connect(this, &Backend::onAllTeamChannelsPopulated, this, [this] {
        _accountCatalogReady = true;
        auto& currentSidebar = SidebarService::instance(*this);
        for (auto& team : storage.teams)
            currentSidebar.retrieveCategories(team.second);
        FollowingModel::instance(*this).ensureThreadsFresh();
    });
    connect(this, &Backend::onRealtimeRecovered, this, [this] {
        if (!loggedIn()) return;
        SidebarService::instance(*this).refreshAccountSnapshot();
        FollowingModel::instance(*this).noteThreadUpdated();
    });
    FollowingModel::instance(*this);
    sidebar.retrieveChannelMemberships();
    retrieveOwnTeams([this](BackendTeam& team) { emit ownTeamDiscovered(team); });
}

} // namespace Mattermost
