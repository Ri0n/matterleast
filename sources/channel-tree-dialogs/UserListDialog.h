/**
 * @file UserListDialog.h
 * @brief
 * @author Lyubomir Filipov
 * @date Apr 16, 2022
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

#include <set>
#include <functional>

#include <QMap>
#include <QMetaObject>
#include <QPointer>
#include <QVariant>
#include <QVector>

#include "FilterListDialog.h"

class QEvent;
class QListWidgetItem;

namespace Mattermost {

class Account;
class Backend;
class BackendTeamMember;
struct UserListEntry;

class UserListDialog: public FilterListDialog {
public:
	using FilterListDialog::FilterListDialog;

	virtual ~UserListDialog ();
public:
    const BackendUser* getSelectedUser ();
    void addContextMenuActions (QMenu& menu, const QVariant& selectedItemData)	override;
    void setItemCountLabel (uint32_t count) 								override;
    void removeRowByData (const BackendUser& user);
    void setProfileBackend(Backend* backend, Account* account = nullptr);
protected:
    void changeEvent(QEvent* event) override;
    void showUserProfile(const BackendUser& user);
    virtual void removeDirectoryUser(const BackendUser&) {}
    void create (const FilterListDialogConfig& cfg, const std::set<UserListEntry>& users);

    QMap<const BackendUser*, QListWidgetItem*> dataToItemMap;
    Backend* profileBackend = nullptr;
    QPointer<Account> profileAccount;

private:
    void clearVisualConnections();
    void refreshUserVisual(const BackendUser* user);
    void ensureVisibleAvatars();

    QVector<QMetaObject::Connection> visualConnections;
    bool avatarViewportTrackingInstalled = false;
};

struct UserListEntry {
    explicit UserListEntry(const BackendTeamMember& member);
    explicit UserListEntry(const BackendUser* user, bool disabledItem = false);

    bool operator<(const UserListEntry& other) const
    {
        if (displayName != other.displayName)
            return displayName < other.displayName;
        return std::less<const BackendUser*>{}(user, other.user);
    }

    const BackendUser* user;
    QString displayName;
    bool disabledItem;
    bool highlight = false;
};

} /* namespace Mattermost */
