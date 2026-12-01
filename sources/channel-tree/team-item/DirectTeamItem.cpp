/**
 * @file DirectTeamItem.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Jun 21, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "DirectTeamItem.h"

#include <QMenu>
#include <QPointer>

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/channel-item/DirectChannelItem.h"
#include "channel-tree-dialogs/UserSearchDialog.h"

namespace Mattermost {

ChannelItem* DirectTeamItem::createChannelItem (ChannelItemWidget* itemWidget)
{
	return new DirectChannelItem (storage, itemWidget);
}

void DirectTeamItem::showContextMenu (const QPoint& pos)
{
	QMenu myMenu;
    if (!session()) return;
    const QPointer<DirectTeamItem> row(this);
    myMenu.addAction("Start conversation", [row] {
        if (auto* backend = row ? row->session() : nullptr)
            UserSearchDialog::showConversationPicker(*backend, row->treeWidget());
    });

	myMenu.exec (pos);
}

} /* namespace Mattermost */
