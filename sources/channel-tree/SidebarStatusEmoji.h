// SPDX-License-Identifier: MIT
#pragma once

#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarTreeModel.h"
#include "ui/UserStatusEmoji.h"

namespace Mattermost {

inline void setSidebarStatusEmoji(SidebarTreeNode& row, EmojiRegistry* registry,
                                  const BackendUser* user, const QFont& font)
{
    QString source;
    const auto image = registry && user
        ? UserStatusEmoji::pixmap(*registry, *user, 18, font, &source) : QPixmap();
    row.setData(SidebarItem::CustomStatusImageSourceRole, source);
    row.setData(SidebarItem::CustomStatusEmojiRole, image.isNull()
        ? QVariant() : QVariant::fromValue(image));
}

} // namespace Mattermost
