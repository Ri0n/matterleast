/**
 * @file ViewChannelMembersListDialog.h
 * @brief 'View Channel Members' context menu item dialog
 * @author Lyubomir Filipov
 * @date Apr 17, 2023
 *
 * Copyright 2021, 2022 Lyubomir Filipov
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
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVector>

#include "UserListDialog.h"
#include "backend/ChannelMemberDirectory.h"

class QPushButton;
class QTimer;
class QWidget;

namespace Mattermost {

class BackendChannel;
class BackendUser;
class LongListWidget;
class UserSearchDialog;

class ViewChannelMembersListDialog: public UserListDialog {
public:
    ViewChannelMembersListDialog(Account& account, Backend& backend,
                                 BackendChannel& channel, QWidget* parent);
    ~ViewChannelMembersListDialog() override;

private:
    void addContextMenuActions(QMenu& menu, const QVariant& selectedItemData) override;
    void setupVirtualList();
    void refreshMemberRoleRow(QWidget* row);
    void refreshMemberRoleRows(const QString& userId = {});
    void updateAddPermission();
    void addMembers();

    QWidget* createMemberRow(int index);
    QWidget* createHeaderRow();
    void showMemberContextMenu(const BackendUser* user, const QPoint& globalPos);

    BackendChannel& channel;
    Backend& backend;
    ChannelMemberDirectory directory;
    LongListWidget* memberList = nullptr;
    QPushButton* addMembersButton = nullptr;
    QPointer<UserSearchDialog> memberPicker;
};

} /* namespace Mattermost */
