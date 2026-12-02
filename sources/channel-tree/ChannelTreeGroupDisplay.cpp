#include "ChannelTree.h"


namespace Mattermost {

void ChannelTree::ensureGroupChannelDisplayName(const QString& channelId)
{
    if (_visibleAccountRootIds.size() > 1)
        return;
    ensureGroupChannelDisplayName(boundAccountId(), channelId);
}

void ChannelTree::ensureGroupChannelDisplayName(const QString& accountId,
                                                const QString& channelId)
{
    if (accountId.isEmpty() && _visibleAccountRootIds.size() > 1)
        return;
    const ScopedId key {accountId.isEmpty() ? boundAccountId() : accountId, channelId};
    _sources.ensureGroupChannelDisplayName(key.first, key.second);
}

} // namespace Mattermost
