/**
 * @file TeamItem.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Dec 27, 2021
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

#include "TeamItem.h"
#include "backend/Backend.h"
#include "channel-tree/ChannelTree.h"

namespace Mattermost {

TeamItem::TeamItem (SidebarTreeView& parent, Storage& storage, const QString& name, const QString& teamId)
:ChannelTreeItem (&parent, QStringList() << name)
,storage (storage)
,teamId (teamId)
{
	QFont font;
	font.setBold (true);
	setFont (0, font);

	setExpanded (true);
}

TeamItem::~TeamItem () = default;

Backend* TeamItem::session() const
{
    auto* tree = qobject_cast<ChannelTree*>(treeView());
    auto* backend = tree ? tree->backendForRow(this) : nullptr;
    return backend && &backend->getStorage() == &storage ? backend : nullptr;
}

} /* namespace Mattermost */

