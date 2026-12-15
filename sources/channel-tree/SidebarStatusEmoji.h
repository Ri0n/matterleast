// SPDX-License-Identifier: MIT
#pragma once

#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarTreeModel.h"
#include "ui/UserStatusEmoji.h"

namespace Mattermost {

struct SidebarStatusEmoji {
    QPixmap image;
    QString source;
};

inline SidebarStatusEmoji sidebarStatusEmoji(EmojiRegistry* registry,
                                             const BackendUser* user, const QFont& font)
{
    SidebarStatusEmoji result;
    if (registry && user)
        result.image = UserStatusEmoji::pixmap(*registry, *user, 18, font, &result.source);
    return result;
}

inline void setSidebarStatusEmoji(SidebarTreeNode& row, const SidebarStatusEmoji& emoji)
{
    row.setData(SidebarItem::CustomStatusImageSourceRole, emoji.source);
    row.setData(SidebarItem::CustomStatusEmojiRole, emoji.image.isNull()
        ? QVariant() : QVariant::fromValue(emoji.image));
}

inline void setSidebarStatusEmoji(SidebarTreeNode& row, EmojiRegistry* registry,
                                  const BackendUser* user, const QFont& font)
{
    setSidebarStatusEmoji(row, sidebarStatusEmoji(registry, user, font));
}

} // namespace Mattermost
