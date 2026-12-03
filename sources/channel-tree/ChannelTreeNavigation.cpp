#include "ChannelTree.h"

#include "backend/Account.h"
#include "backend/Storage.h"
#include "chat-area/ChatArea.h"

namespace Mattermost {

void ChannelTree::openStoredChannel(QString channelID)
{
    if (_visibleAccountRootIds.size() > 1) return;
    openStoredChannelForAccount(std::move(channelID), boundAccountId());
}

void ChannelTree::openStoredChannelForAccount(QString channelID, const QString& accountId)
{
    if (accountId.isEmpty() && _visibleAccountRootIds.size() > 1) return;
    const QString id = accountId.isEmpty() ? boundAccountId() : accountId;
    auto* account = accountForId(id);
    auto* channel = account ? account->storage()->getChannelById(channelID) : nullptr;
    if (!channel || account->storage()->channelMembershipUnconfirmed(channelID)) {
        emit storedChannelOpenFinished(id, channelID, false);
        return;
    }
    openChannelForAccount(channelID, id);
    auto* page = getCurrentPage();
    emit storedChannelOpenFinished(id, channelID, page && &page->getChannel() == channel);
}

} // namespace Mattermost
