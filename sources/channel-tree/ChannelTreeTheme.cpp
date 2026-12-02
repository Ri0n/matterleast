/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. If not, see https://www.gnu.org/licenses/.
 */

#include "ChannelTree.h"

#include <QEvent>

#include "ChannelIcons.h"
#include "RecentMentionsIcon.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

void ChannelTree::changeEvent(QEvent* event)
{
    SidebarTreeView::changeEvent(event);
    if (!event || (event->type() != QEvent::PaletteChange
                   && event->type() != QEvent::ApplicationPaletteChange
                   && event->type() != QEvent::StyleChange)) {
        return;
    }

    // Keep the tree and its viewport on Qt's inherited application palette.
    // Only the pixmaps we derive from palette colours need to be regenerated.
    refreshPaletteDependentIcons();
    viewport()->update();
}

void ChannelTree::refreshPaletteDependentIcons()
{
    for (auto mapIt = sidebarModel()->channelRows().cbegin(); mapIt != sidebarModel()->channelRows().cend(); ++mapIt) {
        for (SidebarTreeNode* row : mapIt.value()) {
            if (!row || row->data(ItemKindRole).toInt() != ChannelItemKind) {
                continue;
            }

            const int type = row->data(ItemChannelTypeRole).toInt();
            if (type == BackendChannel::groupChannel
                || type == BackendChannel::privateChannel
                || type == BackendChannel::publicChannel) {
                row->setData(Qt::DecorationRole, ChannelIcons::conversation(type));
            }
        }
    }

    // Local virtual destinations are direct SidebarTreeNode children and are not
    // present in sidebarModel()->channelRows(). Refresh palette-derived icons explicitly so
    // theme changes do not leave the Recent Mentions @ glyph in the old colour.
    for (SidebarTreeNode* teamItem : sidebarModel()->teamRows()) {
        if (!teamItem) {
            continue;
        }
        for (int rowIndex = 0; rowIndex < teamItem->childCount(); ++rowIndex) {
            SidebarTreeNode* row = teamItem->childNode(rowIndex);
            if (!row
                || row->data(ItemKindRole).toInt() != VirtualDestinationItemKind
                || row->data(ItemDestinationRole).toInt()
                    != SidebarItem::RecentMentionsDestination) {
                continue;
            }
            row->setData(Qt::DecorationRole, recentMentionsIcon(palette()));
        }
    }
}

} // namespace Mattermost
