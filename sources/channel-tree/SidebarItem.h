/**
 * @file SidebarItem.h
 * @brief Shared semantic contract for sidebar tree/list rows.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#pragma once

#include <QtCore/Qt>

namespace Mattermost {
namespace SidebarItem {

/**
 * Logical row kind shared by Channels, Following and Attention.
 *
 * The concrete widget is deliberately not part of this contract. Delegates and
 * alternate views should be able to reason about a row solely from model data.
 */
enum Kind {
    Unknown = 0,
    Team,
    Category,
    Channel,
    Thread,
    VirtualDestination,
    AccountRoot, // View-owned grouping, not a Mattermost team
    SharedConversations, // Combined DM/GM branch in a multi-account View
    ThreadBranch,
};

inline bool isCategory(int kind)
{
    return kind == Category || kind == SharedConversations;
}

/** Local destinations that are not ordinary server sidebar rows. */
enum Destination {
    NoDestination = 0,
    PersonalDestination,
    SavedDestination,
    DraftsDestination,
    RecentMentionsDestination,
    SavedSearchDestination,
};

/**
 * Shared model roles for sidebar rows.
 *
 * ChannelTypeRole stores BackendChannel::type as an integer. PresenceRole is
 * meaningful only for direct-message rows backed by a concrete user.
 */
enum Role {
    KindRole = Qt::UserRole + 1,
    IdRole,
    TeamIdRole,
    MutedRole,
    MentionedRole,
    PresenceRole,
    CustomStatusEmojiRole, // Optional desktop decoration; semantic status is below
    UnreadRole,
    LifetimeRole,
    ChannelTypeRole,
    ChannelIdRole,
    ThreadIdRole,
    DestinationRole,
    // Paint-only accessory action on category rows; does not consume a tree column.
    CategoryActionRole,
    CategoryMenuRole = CategoryActionRole + 2,

    // Keep the numeric slots of retired desktop-only hover/drag roles unused.
    // Regular DM/GM rows can stay materialized outside the current search.
    ConversationSearchExcludedRole = CategoryMenuRole + 6,

    // Durable local account identity of a row. The same remote team/channel
    // IDs may exist on different Mattermost servers. Append rather than
    // renumber existing delegate/drag roles.
    AccountIdRole,
    CategoryCollapsedRole,
    UrgentRole,
    UserIdRole,
    CustomStatusNameRole,
    CustomStatusTextRole,
    CategoryTypeRole,
    QueueDividerRole, // Non-interactive boundary between Activity groups
    DraftCountRole, // Account-wide count, only for the Drafts destination
    CustomStatusImageSourceRole, // Local desktop animation source; never a wire identity
    ThreadTitleRole,
    ThreadSnippetRole,
    UnreadMentionCountRole,
};

} // namespace SidebarItem
} // namespace Mattermost
