/**
 * @file ChannelMemberDirectory.cpp
 * @brief Shared channel member directory and role state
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

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>

namespace Mattermost {

class Backend;
class BackendChannel;
class BackendUser;

struct ChannelMemberRoleState {
    enum class Kind { Unknown, Member, Guest, ChannelAdmin, SystemAdmin };
    Kind kind = Kind::Unknown;
    bool admin = false;
    bool editable = false;
    bool contextAction = false;
    bool pending = false;
};

// Session-scoped directory. The canonical profile/membership data stays in
// Storage; this source owns only ordering, query demand and command state.
class ChannelMemberDirectory final : public QObject {
    Q_OBJECT
public:
    explicit ChannelMemberDirectory(Backend& backend, BackendChannel& channel,
                                    QObject* parent = nullptr);
    bool active() const { return active_; }
    void start();
    int itemCount() const;
    QString userIdAt(int index) const;
    const BackendUser* userAt(int index) const;
    void requestRange(int first, int last);
    void setSearchText(const QString& text);
    bool canAddMembers() const { return active_ && canAdd_; }
    bool rolePermissionReady() const { return roleReady_; }
    void refreshAddPermission();
    ChannelMemberRoleState roleState(const QString& userId) const;
    void setMemberRole(const QString& userId, bool admin);
    bool canRemoveMember(const QString& userId) const;
    bool removalPending(const QString& userId) const { return pendingRemovals.contains(userId); }
    void removeMember(const QString& userId);

signals:
    void resetting();
    void itemCountChanged(int count);
    void rangeAvailable(int first, int last);
    void rangeFinished(int first, int last);
    void addPermissionChanged();
    void rolesChanged(const QString& userId);
    void roleChangeFailed(const QString& error);
    void removalChanged(const QString& userId);
    void removalFailed(const QString& error);
    void retired();

private:
    struct PendingRange {
        int first;
        int last;
        QSet<int> pages;
    };
    void retire();
    void refreshRolePermission();
    void reloadMemberCount();
    void resetPagedMembers();
    void loadMemberPage(int page);
    void completePage(int page, bool accepted);
    void finishAllRequests();
    void reapplyLoadedPages();
    void performSearch();
    void showSearchResults(QStringList users);
    void restorePagedMembers();

    Backend& backend;
    BackendChannel& channel;
    QTimer searchTimer;
    QVector<QString> memberIds;
    QStringList searchUsers;
    QVector<PendingRange> pendingRanges;
    QSet<int> loadedPages;
    QSet<int> inFlightPages;
    QSet<QString> pendingRoleUpdates;
    QSet<QString> pendingRemovals;
    QString searchTerm;
    int memberCount = 0;
    quint64 memberGeneration = 0;
    quint64 searchGeneration = 0;
    quint64 permissionGeneration = 0;
    quint64 rolePermissionGeneration = 0;
    bool searchMode = false;
    bool active_ = true;
    bool started_ = false;
    bool canAdd_ = false;
    bool canEditRoles = false;
    bool roleReady_ = false;
};

} // namespace Mattermost
