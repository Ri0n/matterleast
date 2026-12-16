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

#include "ChannelMemberDirectory.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <QRegularExpression>
#include <QCollator>

#include "Backend.h"
#include "ChannelMemberPagePolicy.h"
#include "Storage.h"
#include "UserProfileService.h"
#include "types/BackendChannel.h"
#include "types/BackendChannelMember.h"
#include "types/BackendUser.h"

namespace Mattermost {
namespace {
constexpr int ChannelMemberPageSize = 50;
constexpr int MemberSearchDelayMs = 200;
constexpr int MemberSearchLimit = 100;

QStringList splitRoleNames(const QString& roles)
{
    // Mattermost role names are whitespace separated; legacy persisted
    // profile data may also contain commas.
    return roles.split(QRegularExpression(QStringLiteral("[\\s,]+")),
                       Qt::SkipEmptyParts);
}


void sortMemberIdsIfNeeded(QStringList& ids, const Storage& storage)
{
    if (ids.size() < 2)
        return;
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    QVector<QPair<QString, QString>> names;
    names.reserve(ids.size());
    for (const auto& id : std::as_const(ids))
        names.append({storage.getUserDisplayNameByUserId(id), id});
    const auto less = [&collator](const auto& left, const auto& right) {
        const int order = collator.compare(left.first, right.first);
        return order != 0 ? order < 0 : left.second < right.second;
    };
    if (std::is_sorted(names.cbegin(), names.cend(), less))
        return;
    std::sort(names.begin(), names.end(), less);
    for (int i = 0; i < names.size(); ++i)
        ids[i] = std::move(names[i].second);
}


} // namespace

ChannelMemberDirectory::ChannelMemberDirectory(Backend& backend, BackendChannel& channel,
                                               QObject* parent)
    : QObject(parent), backend(backend), channel(channel)
{
    searchTimer.setSingleShot(true);
    searchTimer.setInterval(MemberSearchDelayMs);
    connect(&searchTimer, &QTimer::timeout, this, &ChannelMemberDirectory::performSearch);
    connect(&backend, &Backend::sessionEnding, this, &ChannelMemberDirectory::retire);
    connect(&backend, &QObject::destroyed, this, &ChannelMemberDirectory::retire);
    connect(&channel, &BackendChannel::onLeave, this, &ChannelMemberDirectory::retire);
    connect(&channel, &QObject::destroyed, this, &ChannelMemberDirectory::retire);
    connect(&channel, &BackendChannel::onUpdated, this, [this] {
        refreshAddPermission();
        refreshRolePermission();
    });
    connect(&channel, &BackendChannel::onUserRemoved, this, [this] {
        resetPagedMembers();
        refreshAddPermission();
        refreshRolePermission();
    });
    connect(&channel, &BackendChannel::onUserAdded, this, [this] { resetPagedMembers(); });
}

void ChannelMemberDirectory::start()
{
    if (!active_ || started_) return;
    started_ = true;
    resetPagedMembers();
    refreshAddPermission();
    refreshRolePermission();
}

void ChannelMemberDirectory::retire()
{
    if (!active_) return;
    active_ = false;
    searchTimer.stop();
    ++memberGeneration;
    ++searchGeneration;
    ++permissionGeneration;
    ++rolePermissionGeneration;
    finishAllRequests();
    emit retired();
}

int ChannelMemberDirectory::itemCount() const
{
    return active_ ? (searchMode ? static_cast<int>(searchUsers.size()) : memberCount) : 0;
}

QString ChannelMemberDirectory::userIdAt(int index) const
{
    if (index < 0 || index >= itemCount()) return {};
    if (searchMode) {
        return searchUsers.at(index);
    }
    return memberIds.value(index);
}

const BackendUser* ChannelMemberDirectory::userAt(int index) const
{
    if (!active_) return nullptr;
    const auto id = userIdAt(index);
    return id.isEmpty() ? nullptr : backend.getStorage().getUserById(id);
}

void ChannelMemberDirectory::refreshAddPermission()
{
    if (!active_) return;
    const auto generation = ++permissionGeneration;
    canAdd_ = false;
    emit addPermissionChanged();
    emit rolesChanged({});
    QPointer<ChannelMemberDirectory> guard(this);
    backend.canAddChannelMembers(channel, [guard, generation](bool allowed) {
        if (!guard || !guard->active_ || generation != guard->permissionGeneration) return;
        guard->canAdd_ = allowed;
        emit guard->addPermissionChanged();
        emit guard->rolesChanged({});
    });
}

void ChannelMemberDirectory::refreshRolePermission()
{
    if (!active_) return;
    const auto generation = ++rolePermissionGeneration;
    canEditRoles = false;
    roleReady_ = false;
    emit rolesChanged({});
    QPointer<ChannelMemberDirectory> guard(this);
    backend.canManageChannelRoles(channel, [guard, generation](bool allowed) {
        if (!guard || !guard->active_ || generation != guard->rolePermissionGeneration) return;
        guard->canEditRoles = allowed;
        guard->roleReady_ = true;
        emit guard->rolesChanged({});
    });
}

ChannelMemberRoleState ChannelMemberDirectory::roleState(const QString& userId) const
{
    ChannelMemberRoleState result;
    if (!active_) return result;
    const auto it = channel.members.constFind(userId);
    if (it == channel.members.cend()) return result;
    const auto& member = it.value();
    const auto* user = backend.getStorage().getUserById(userId);
    const auto roles = splitRoleNames(member.roles);
    const auto systemRoles = user ? splitRoleNames(user->roles.join(QLatin1Char(' '))) : QStringList();
    const bool guest = roles.contains(QStringLiteral("channel_guest"))
        || systemRoles.contains(QStringLiteral("system_guest"));
    const bool systemAdmin = systemRoles.contains(QStringLiteral("system_admin"));
    result.admin = member.isAdmin || roles.contains(QStringLiteral("channel_admin"));
    result.kind = systemAdmin ? ChannelMemberRoleState::Kind::SystemAdmin
        : result.admin ? ChannelMemberRoleState::Kind::ChannelAdmin
        : guest ? ChannelMemberRoleState::Kind::Guest : ChannelMemberRoleState::Kind::Member;
    result.editable = canEditRoles && user && !guest && !systemAdmin;
    // Preserve the original context action for system administrators.
    result.contextAction = canEditRoles && user && !guest;
    result.pending = pendingRoleUpdates.contains(userId);
    return result;
}

void ChannelMemberDirectory::setMemberRole(const QString& userId, bool admin)
{
    const auto state = roleState(userId);
    if (!state.contextAction || state.pending || state.admin == admin) {
        emit rolesChanged(userId);
        return;
    }
    pendingRoleUpdates.insert(userId);
    emit rolesChanged(userId);
    QPointer<ChannelMemberDirectory> guard(this);
    backend.setChannelMemberAdmin(channel, userId, admin,
        [guard, userId](bool success, const QString& error) {
            if (!guard || !guard->active_) return;
            guard->pendingRoleUpdates.remove(userId);
            emit guard->rolesChanged(userId);
            if (!success) emit guard->roleChangeFailed(error);
        });
}

bool ChannelMemberDirectory::canRemoveMember(const QString& userId) const
{
    if (!active_ || !canAdd_ || userId.isEmpty() || userId == backend.getLoginUser().id)
        return false;
    const auto state = roleState(userId);
    // The member-management right does not imply permission to remove an administrator.
    if (state.kind == ChannelMemberRoleState::Kind::Unknown
        || state.kind == ChannelMemberRoleState::Kind::SystemAdmin)
        return false;
    return !state.admin || (roleReady_ && canEditRoles);
}

void ChannelMemberDirectory::removeMember(const QString& userId)
{
    if (!canRemoveMember(userId) || pendingRemovals.contains(userId)) return;
    pendingRemovals.insert(userId);
    emit removalChanged(userId);
    const QPointer<ChannelMemberDirectory> guard(this);
    backend.removeUserFromChannel(channel, userId, [guard, userId](bool success, const QString& error) {
        if (!guard || !guard->active_) return;
        guard->pendingRemovals.remove(userId);
        emit guard->removalChanged(userId);
        if (guard && !success) emit guard->removalFailed(error);
    });
}

void ChannelMemberDirectory::reloadMemberCount()
{
    const auto generation = memberGeneration;
    QPointer<ChannelMemberDirectory> guard(this);
    UserProfileService::instance(backend).queryChannelMemberCount(channel,
        [guard, generation](int count) {
            if (!guard || !guard->active_ || generation != guard->memberGeneration) return;
            guard->memberCount = std::max(0, count);
            guard->memberIds.resize(guard->memberCount);
            if (!guard->searchMode) {
                emit guard->itemCountChanged(guard->memberCount);
                guard->reapplyLoadedPages();
            }
        });
}

void ChannelMemberDirectory::resetPagedMembers()
{
    if (!active_) return;
    ++memberGeneration;
    finishAllRequests();
    loadedPages.clear();
    inFlightPages.clear();
    memberIds.clear();
    memberCount = 0;
    if (!searchMode) emit resetting();
    reloadMemberCount();
}

void ChannelMemberDirectory::requestRange(int first, int last)
{
    if (first < 0 || last < first) return;
    if (!active_ || searchMode || first >= memberCount) {
        emit rangeFinished(first, last);
        return;
    }
    PendingRange pending{first, last, {}};
    const int firstPage = first / ChannelMemberPageSize;
    const int lastPage = std::min(last, memberCount - 1) / ChannelMemberPageSize;
    for (int page = firstPage; page <= lastPage; ++page) {
        if (!loadedPages.contains(page)) pending.pages.insert(page);
    }
    if (pending.pages.isEmpty()) {
        emit rangeFinished(first, last);
        return;
    }
    const auto pages = pending.pages;
    pendingRanges.push_back(std::move(pending));
    for (int page = firstPage; page <= lastPage; ++page)
        if (pages.contains(page)) loadMemberPage(page);
}

void ChannelMemberDirectory::loadMemberPage(int page)
{
    if (!active_ || page < 0 || loadedPages.contains(page) || inFlightPages.contains(page)) return;
    inFlightPages.insert(page);
    const auto generation = memberGeneration;
    QPointer<ChannelMemberDirectory> guard(this);
    UserProfileService::instance(backend).loadChannelMembersPage(channel, page, ChannelMemberPageSize,
        [guard, generation, page](QStringList userIds) {
            if (!guard || !guard->active_ || generation != guard->memberGeneration) return;
            guard->inFlightPages.remove(page);
            const int pageStart = page * ChannelMemberPageSize;
            const auto decision = channelMemberPageDecision(guard->memberCount,
                pageStart, ChannelMemberPageSize, static_cast<int>(userIds.size()));
            if (!decision.acceptPage) {
                guard->completePage(page, false);
                return;
            }
            // A complete small channel can use the local display-name
            // policy. Keep global server username order for paged channels.
            if (page == 0 && guard->memberCount <= ChannelMemberPageSize
                && userIds.size() == guard->memberCount)
                sortMemberIdsIfNeeded(userIds, guard->backend.getStorage());
            for (int offset = 0; offset < decision.availableCount; ++offset)
                guard->memberIds[pageStart + offset] = userIds.at(offset);
            guard->loadedPages.insert(page);
            if (!guard->searchMode && decision.availableCount > 0)
                emit guard->rangeAvailable(pageStart, pageStart + decision.availableCount - 1);
            guard->completePage(page, true);
        });
}

void ChannelMemberDirectory::completePage(int page, bool accepted)
{
    QVector<PendingRange> finished;
    for (int i = 0; i < pendingRanges.size();) {
        auto& pending = pendingRanges[i];
        const bool contained = pending.pages.remove(page);
        if (!pending.pages.isEmpty() && (accepted || !contained)) {
            ++i;
            continue;
        }
        finished.push_back(std::move(pending));
        pendingRanges.removeAt(i);
    }
    for (const auto& range : finished) emit rangeFinished(range.first, range.last);
}

void ChannelMemberDirectory::finishAllRequests()
{
    const auto ranges = std::exchange(pendingRanges, {});
    for (const auto& range : ranges) emit rangeFinished(range.first, range.last);
}

void ChannelMemberDirectory::reapplyLoadedPages()
{
    if (searchMode) return;
    for (int page : std::as_const(loadedPages)) {
        const int first = page * ChannelMemberPageSize;
        const int last = std::min(memberCount, first + ChannelMemberPageSize) - 1;
        if (last >= first) emit rangeAvailable(first, last);
    }
}

void ChannelMemberDirectory::setSearchText(const QString& text)
{
    if (!active_) return;
    searchTimer.stop();
    searchTerm = text.trimmed();
    ++searchGeneration;

    if (searchTerm.isEmpty()) {
        searchUsers.clear();
        searchMode = false;
        restorePagedMembers();
        return;
    }

    QStringList localMatches;
    QSet<QString> seen;
    QVector<int> pages = loadedPages.values().toVector();
    std::sort(pages.begin(), pages.end());
    for (int page : std::as_const(pages)) {
        const int first = page * ChannelMemberPageSize;
        const int last = std::min(static_cast<int>(memberIds.size()),
                                  first + ChannelMemberPageSize);
        for (int index = first; index < last; ++index) {
            const QString& userId = memberIds.at(index);
            if (userId.isEmpty() || seen.contains(userId)) {
                continue;
            }
            const BackendUser* user = backend.getStorage().getUserById(userId);
            if (user && UserProfileService::matchesUserSearch(*user, searchTerm)) {
                localMatches.push_back(userId);
                seen.insert(userId);
                if (localMatches.size() == MemberSearchLimit)
                    break;
            }
        }
        if (localMatches.size() == MemberSearchLimit)
            break;
    }

    searchMode = true;
    showSearchResults(std::move(localMatches));
    searchTimer.start();
}

void ChannelMemberDirectory::performSearch()
{
    if (!active_ || searchTerm.isEmpty()) {
        return;
    }

    UserSearchOptions options;
    options.term = searchTerm;
    options.inChannelId = channel.id;
    options.allowInactive = true;
    options.limit = MemberSearchLimit;

    const auto generation = searchGeneration;
    QPointer<ChannelMemberDirectory> guard(this);
    UserProfileService::instance(backend).searchUsers(
        options,
        [guard, generation](QVector<const BackendUser*> users) mutable {
            if (!guard || !guard->active_ || generation != guard->searchGeneration
                || guard->searchTerm.isEmpty()) {
                return;
            }

            QStringList userIds;
            userIds.reserve(users.size());
            for (const BackendUser* user : std::as_const(users)) {
                if (user) {
                    userIds.push_back(user->id);
                }
            }

            // Presence and uncached channel roles are independent requests.
            // Complete both before displaying results so the role label does
            // not momentarily show Unknown for otherwise valid members.
            auto pending = std::make_shared<int>(2);
            const auto complete =
                [guard, generation, userIds, pending]() mutable {
                    if (--*pending != 0) {
                        return;
                    }
                    if (guard && guard->active_ && generation == guard->searchGeneration
                        && !guard->searchTerm.isEmpty()) {
                        guard->showSearchResults(std::move(userIds));
                    }
                };
            auto& profiles = UserProfileService::instance(guard->backend);
            profiles.ensureStatuses(userIds, complete);
            profiles.loadChannelMemberRolesByIds(guard->channel, userIds, complete);
        });
}

void ChannelMemberDirectory::showSearchResults(
    QStringList users)
{
    // /users/search does not accept an ordering parameter. Both immediate
    // cached matches and the bounded server response use the same order.
    sortMemberIdsIfNeeded(users, backend.getStorage());
    finishAllRequests();
    emit resetting();
    searchMode = true;
    searchUsers = std::move(users);
    emit itemCountChanged(itemCount());
    if (!searchUsers.isEmpty()) emit rangeAvailable(0, itemCount() - 1);
}

void ChannelMemberDirectory::restorePagedMembers()
{
    finishAllRequests();
    emit resetting();
    emit itemCountChanged(memberCount);
    reapplyLoadedPages();
}

} // namespace Mattermost
