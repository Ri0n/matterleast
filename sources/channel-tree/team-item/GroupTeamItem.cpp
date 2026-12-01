/**
 * @file GroupTeamItem.cpp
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

#include "GroupTeamItem.h"

#include <QMenu>
#include <QPointer>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree/channel-item/GroupChannelItem.h"
#include "channel-tree-dialogs/TeamChannelsListDialog.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "channel-tree-dialogs/ViewTeamMembersListDialog.h"

namespace Mattermost {

ChannelItem* GroupTeamItem::createChannelItem (ChannelItemWidget* itemWidget)
{
	return new GroupChannelItem (storage, itemWidget);
}

void GroupTeamItem::showContextMenu(const QPoint& pos)
{
    if (!session()) return;
    QMenu menu;
    auto* tree = qobject_cast<ChannelTree*>(treeWidget());
    if (!tree) return;
    const QPointer<Account> account(tree->accountForId(data(0, ChannelTree::ItemAccountIdRole).toString()));
    const QPointer<GroupTeamItem> row(this);

    menu.addAction("View Team Members", [row, account] {
        auto* backend = row ? row->session() : nullptr;
        if (!backend) return;
        if (auto* team = row->storage.getTeamById(row->teamId)) {
            auto* dialog = new ViewTeamMembersListDialog(*backend, *team, row->treeWidget(), account.data());
            dialog->show();
        }
    });
    menu.addAction("Start conversation", [row, account] {
        if (auto* backend = row ? row->session() : nullptr)
            UserSearchDialog::showConversationPicker(*backend, row->treeWidget(), account.data());
    });
    menu.addAction("Add user to the team", [row, account] {
        auto* backend = row ? row->session() : nullptr;
        if (!backend) return;
        auto* team = row->storage.getTeamById(row->teamId);
        if (!team) return;
        FilterListDialogConfig dialogCfg {
            "Add user to team - Mattermost",
            "Search for a user to add to the '" + team->display_name + "' team:",
            "Search users by name:",
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
            ""
        };
        UserSearchOptions options;
        options.notInTeamId = team->id;
        auto* dialog = new UserSearchDialog(*backend, dialogCfg, options, {}, row->treeWidget(),
                                             UserSearchDialog::Mode::UserSelection, account.data());
        const QPointer<Backend> sessionGuard(backend);
        const QPointer<BackendTeam> teamGuard(team);
        QObject::connect(dialog, &UserSearchDialog::accepted, dialog,
            [sessionGuard, teamGuard, dialog] {
                if (!sessionGuard || !teamGuard) return;
                if (const auto* user = dialog->getSelectedUser())
                    sessionGuard->addUserToTeam(*teamGuard, user->id);
            });
        dialog->show();
    });
    menu.addAction("View Public Channels", [row] {
        auto* backend = row ? row->session() : nullptr;
        if (!backend) return;
        if (auto* team = row->storage.getTeamById(row->teamId))
            TeamChannelsListDialog::showForTeam(*backend, *team, row->treeWidget());
    });
    menu.exec(pos);
}

} /* namespace Mattermost */
