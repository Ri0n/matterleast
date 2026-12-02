/**
 * @file ChannelTreeRealtime.cpp
 * @brief Reconcile realtime DM/GM channels with the server-backed sidebar.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 */

#include "ChannelTree.h"

#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

void ChannelTree::admitStoredConversation(BackendChannel& channel)
{
    for (const QString& id : sidebarAccountIds()) {
        const auto context = sidebarContext(id);
        if (context.storage != &channel.storage || !context.model)
            continue;
        observeSidebarSignals(*context.model);
        context.model->admitStoredConversation(channel);
        return;
    }
}

} // namespace Mattermost
