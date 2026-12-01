/**
 * @file ChannelItem.h
 * @brief
 * @author Lyubomir Filipov
 * @date Mar 30, 2022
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

#pragma once

#include "ChannelTreeItem.h"
#include "fwd.h"

class ChannelItemWidget;

namespace Mattermost {

class Storage;

class ChannelItem: public ChannelTreeItem {
public:
	explicit ChannelItem (Storage& storage, ChannelItemWidget* itemWidget);
	virtual ~ChannelItem ();
public:
    void setIcon (const QIcon &icon);
    void setLabel (const QString& label);
    void setWidget (ChannelItemWidget* itemWidget);
    void setMuted (bool muted);
    void setUnread (bool unread);
    void setMentioned (bool mentioned);
    void setStatus (const QString& status);
    // One implementation for every channel/DM/GM sidebar row.
    void showContextMenu(const QPoint& pos) override;
protected:
    BackendChannel* backendChannel() const;

    Storage& storage;
    ChannelItemWidget* 	widget;
};

} /* namespace Mattermost */
