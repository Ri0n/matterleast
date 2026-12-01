#include "Backend.h"
#include "RealtimeFallbackService.h"

#include "FollowingModel.h"
#include "DraftService.h"
#include "PendingPostService.h"
#include "ConversationsManager.h"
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
    if (!_realtimeFallback)
        _realtimeFallback = new RealtimeFallbackService(*this);
    // Transitional standalone compatibility: create only locally owned
    // services. Managed sessions have already been composed by Account.
    if (!_conversations || _conversations->parent() == this) {
        if (_drafts && _drafts->parent() == this && _drafts->initialized())
            _drafts->setBackend(this);
        pendingPosts();
        conversations();
        followingModel();
    }
    UserProfileService::instance(*this).clear();
    auto& webappPlugins = WebappPluginService::instance(*this);
    webappPlugins.clear();
    webappPlugins.refresh();

    emit accountDataStarting();
    retrieveOwnTeams([this](BackendTeam& team) { emit ownTeamDiscovered(team); });
}

} // namespace Mattermost
