/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ChannelTree.h"
#include "ChannelIcons.h"

#include "backend/types/BackendChannel.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {

void ChannelTree::handleChannelUpdated(const QString& accountId, const QString& channelId)
{
    const auto context = sidebarContext(accountId);
    auto* channel = context.storage ? context.storage->getChannelById(channelId) : nullptr;
    if (!channel)
        return;
    const auto items = sidebarModel()->channelRows().value({accountId, channelId});
    for (SidebarTreeNode* row : items) {
        if (!row || row->data(ItemKindRole).toInt() != ChannelItemKind) {
            continue;
        }
        // The source has already updated semantic roles. Only desktop decoration remains.
        if (channel->type != BackendChannel::directChannel
            && row->data(Qt::DecorationRole).value<QIcon>().isNull())
            row->setData(Qt::DecorationRole, ChannelIcons::conversation(channel->type));
    }
    if (channel->type == BackendChannel::directChannel
        || channel->type == BackendChannel::groupChannel)
        refreshMergedConversations();
    if (channel->type == BackendChannel::directChannel) {
        if (const BackendUser* user = context.storage->getUserById(channel->name)) {
            updateDirectCustomStatusForAccount(accountId, *user);
        }
    }
}

} // namespace Mattermost
