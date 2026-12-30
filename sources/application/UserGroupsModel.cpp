// SPDX-License-Identifier: MIT
#include "UserGroupsModel.h"

#include <algorithm>
#include <utility>
#include "backend/Account.h"
#include "backend/ActiveDirectory.h"
#include "backend/Backend.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendUser.h"
#include "UserGroupEditorPolicy.h"

namespace Mattermost {
namespace {
QVariantMap groupRow(const MentionGroup& group)
{
    return {{"id", group.id}, {"name", group.name}, {"displayName", group.displayName},
            {"label", group.displayName.isEmpty() ? group.name : group.displayName},
            {"count", group.memberCount}, {"editable", group.isCustom() && !group.isArchived()},
            {"archived", group.isArchived()}};
}
QVariantMap memberRow(const MentionGroupMember& member, const QString& label)
{
    return {{"id", member.id}, {"label", label},
            {"username", member.username}};
}
}

UserGroupsModel::UserGroupsModel(QObject* parent) : QObject(parent)
{
    for (auto* timer : {&_groupTimer, &_userTimer}) {
        timer->setSingleShot(true);
        timer->setInterval(250);
    }
    connect(&_groupTimer, &QTimer::timeout, this, &UserGroupsModel::fetchGroups);
    connect(&_userTimer, &QTimer::timeout, this, &UserGroupsModel::fetchUsers);
}

Account* UserGroupsModel::account() const { return _owner.data(); }
QString UserGroupsModel::accountId() const { return _owner ? _owner->id() : QString(); }

bool UserGroupsModel::active() const
{
    return _owner && _session && _owner->backend() == _session.data()
        && _owner->state() == AccountConnectionState::Connected && !_session->networkSession().retired();
}

bool UserGroupsModel::canEdit() const
{
    return active() && _editing && !_mentionOnly && _membersReady
        && (newGroup() || (_group.isCustom() && !_group.isArchived()));
}

QVariantList UserGroupsModel::groups() const
{
    QVariantList rows;
    for (const auto& group : _groups)
        rows.append(groupRow(group));
    return rows;
}

QVariantMap UserGroupsModel::group() const { return groupRow(_group); }

QString UserGroupsModel::memberName(const MentionGroupMember& member) const
{
    if (active()) {
        const auto local = _session->getStorage().directoryName(member.id, member.username);
        if (!local.isEmpty()) return local;
    }
    return member.displayName.isEmpty() ? member.username : member.displayName;
}

QVariantList UserGroupsModel::members() const
{
    auto members = _members.values();
    for (auto& member : members) member.displayName = memberName(member);
    std::sort(members.begin(), members.end(), [](const auto& a, const auto& b) {
        return a.displayName.compare(b.displayName, Qt::CaseInsensitive) < 0;
    });
    QVariantList rows;
    for (const auto& member : members)
        rows.append(memberRow(member, member.displayName));
    return rows;
}

QVariantList UserGroupsModel::candidates() const
{
    QVariantList rows;
    for (const auto& candidate : _candidates)
        if (!_members.contains(candidate.id))
            rows.append(memberRow(candidate, memberName(candidate)));
    return rows;
}

void UserGroupsModel::clearEditor()
{
    ++_userGeneration;
    _userTimer.stop();
    _userQuery.clear();
    _editing = _membersReady = false;
    _group = {};
    _members.clear();
    _confirmed.clear();
    _candidates.clear();
}

void UserGroupsModel::reset()
{
    ++_generation;
    _groupTimer.stop();
    clearEditor();
    if (_owner)
        disconnect(_owner.data(), nullptr, this, nullptr);
    if (_session)
        disconnect(_session.data(), nullptr, this, nullptr);
    disconnect(_directoryConnection);
    _owner.clear();
    _session.clear();
    _groups.clear();
    _query.clear();
    _error.clear();
    _loading = _saving = _mentionOnly = false;
}

void UserGroupsModel::clear()
{
    reset();
    emit changed();
}

bool UserGroupsModel::bindOwner(Account& owner)
{
    reset();
    _owner = &owner;
    _session = owner.backend();
    if (!active()) {
        clear();
        return false;
    }
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (auto* directory = ActiveDirectory::forSession(_session.data()))
        _directoryConnection = connect(directory, &ActiveDirectory::changed, this, [this] {
            if (_editing && active()) emit changed();
        });
#endif
    connect(&owner, &Account::stateChanged, this, [this] { if (!active()) clear(); });
    connect(&owner, &Account::sessionChanged, this, [this](Backend*) { if (!active()) clear(); });
    connect(&owner, &Account::retainedDataClearing, this, &UserGroupsModel::clear);
    connect(&owner, &QObject::destroyed, this, &UserGroupsModel::clear);
    connect(_session.data(), &QObject::destroyed, this, &UserGroupsModel::clear);
    connect(_session.data(), &Backend::sessionEnding, this, &UserGroupsModel::clear);
    return true;
}

void UserGroupsModel::open(Account& owner)
{
    if (bindOwner(owner))
        searchGroups({});
}

bool UserGroupsModel::openMention(Account& owner, const MentionGroup& group)
{
    if (group.id.isEmpty() || !bindOwner(owner))
        return false;
    _mentionOnly = true;
    _group = group;
    _editing = true;
    loadMembers();
    return true;
}

void UserGroupsModel::searchGroups(const QString& query)
{
    if (!active() || _editing || _saving)
        return;
    ++_generation;
    _query = query.trimmed();
    _groups.clear();
    _error.clear();
    _loading = true;
    _groupTimer.start();
    emit changed();
}

void UserGroupsModel::fetchGroups()
{
    if (!active() || _editing)
        return;
    const auto generation = _generation;
    const QPointer<UserGroupsModel> guard(this);
    MentionGroupService::instance(*_session).searchGroups(_query, 100,
        [guard, generation](QVector<MentionGroup> rows) {
            if (!guard || !guard->active() || guard->_generation != generation)
                return;
            std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
                return (a.displayName.isEmpty() ? a.name : a.displayName)
                    .compare(b.displayName.isEmpty() ? b.name : b.displayName, Qt::CaseInsensitive) < 0;
            });
            guard->_groups = std::move(rows);
            guard->_loading = false;
            emit guard->changed();
        }, [guard, generation](const QString& error) {
            if (!guard || !guard->active() || guard->_generation != generation)
                return;
            guard->_loading = false;
            guard->_error = error;
            emit guard->changed();
        });
}

bool UserGroupsModel::openGroup(const QString& id)
{
    if (!active() || busy() || _editing)
        return false;
    const auto found = std::find_if(_groups.cbegin(), _groups.cend(),
        [&id](const auto& group) { return group.id == id; });
    if (found == _groups.cend())
        return false;
    _group = *found;
    _editing = true;
    loadMembers();
    return true;
}

bool UserGroupsModel::createGroup()
{
    if (!active() || _saving || _editing)
        return false;
    ++_generation;
    _groupTimer.stop();
    _loading = false;
    clearEditor();
    _editing = _membersReady = true;
    _error.clear();
    emit changed();
    return true;
}

void UserGroupsModel::loadMembers()
{
    if (!active() || !_editing || newGroup() || busy() || _membersReady)
        return;
    const auto generation = ++_generation;
    _membersReady = false;
    _loading = true;
    _error.clear();
    const QPointer<UserGroupsModel> guard(this);
    emit changed();
    if (!guard || !guard->active() || guard->_generation != generation)
        return;
    MentionGroupService::instance(*_session).retrieveMembers(_group.id,
        [guard, generation](QVector<MentionGroupMember> rows) {
            if (!guard || !guard->active() || guard->_generation != generation)
                return;
            guard->_members.clear();
            guard->_confirmed.clear();
            for (auto& row : rows) {
                const auto id = row.id;
                guard->_confirmed.insert(id);
                guard->_members.insert(id, std::move(row));
            }
            guard->_membersReady = true;
            guard->_loading = false;
            emit guard->changed();
        }, [guard, generation](const QString& error) {
            if (!guard || !guard->active() || guard->_generation != generation)
                return;
            guard->_loading = false;
            guard->_error = error;
            emit guard->changed();
        });
}

void UserGroupsModel::back()
{
    if (!_editing || _saving)
        return;
    _loading = false;
    clearEditor();
    searchGroups(_query);
}

void UserGroupsModel::searchUsers(const QString& query)
{
    if (!canEdit() || _saving)
        return;
    ++_userGeneration;
    _userTimer.stop();
    _userQuery = query.trimmed();
    _candidates.clear();
    if (_userQuery.size() >= 2)
        _userTimer.start();
    emit changed();
}

void UserGroupsModel::fetchUsers()
{
    if (!canEdit() || _saving || _userQuery.size() < 2)
        return;
    UserSearchOptions options;
    options.term = _userQuery;
    options.limit = 50;
    const auto generation = _userGeneration;
    const QPointer<UserGroupsModel> guard(this);
    UserProfileService::instance(*_session).searchUsers(options,
        [guard, generation](QVector<const BackendUser*> users) {
            if (!guard || !guard->canEdit() || guard->_saving || guard->_userGeneration != generation)
                return;
            guard->_candidates.clear();
            for (const auto* user : users)
                if (user && !user->id.isEmpty() && !user->delete_at)
                    guard->_candidates.insert(user->id, {user->id, user->username, user->serverDisplayName()});
            emit guard->changed();
        });
}

void UserGroupsModel::toggleMember(const QString& id)
{
    if (!canEdit() || busy())
        return;
    if (!_members.remove(id)) {
        const auto candidate = _candidates.constFind(id);
        if (candidate == _candidates.cend())
            return;
        _members.insert(id, candidate.value());
    }
    emit changed();
}

QString UserGroupsModel::suggestMention(const QString& name) const { return suggestedGroupMention(name); }

void UserGroupsModel::save(const QString& name, const QString& mention)
{
    if (!canEdit() || busy())
        return;
    _error = userGroupValidationMessage(validateUserGroupEditor(name, mention, _members.size(), newGroup()));
    if (!_error.isEmpty()) {
        emit changed();
        return;
    }
    const auto generation = ++_generation;
    ++_userGeneration;
    _userTimer.stop();
    _saving = true;
    const auto display = name.trimmed(), canonical = canonicalGroupMention(mention);
    const QPointer<UserGroupsModel> guard(this);
    emit changed();
    if (!guard || !guard->active() || guard->_generation != generation)
        return;
    auto& service = MentionGroupService::instance(*_session);
    if (newGroup()) {
        service.createCustomGroup(display, canonical, _members.keys(),
            [guard, generation](MentionGroupMutationResult result) {
                if (guard && guard->active() && guard->_generation == generation)
                    guard->finishSave(std::move(result));
            });
    } else {
        QSet<QString> desired;
        for (auto it = _members.cbegin(); it != _members.cend(); ++it)
            desired.insert(it.key());
        service.updateCustomGroupAndMembers(_group.id, display, canonical, _confirmed, desired,
            [guard, generation](MentionGroupMutationResult result, QSet<QString> confirmed) {
                if (!guard || !guard->active() || guard->_generation != generation)
                    return;
                guard->_confirmed = std::move(confirmed);
                guard->finishSave(std::move(result));
            });
    }
}

void UserGroupsModel::finishSave(MentionGroupMutationResult result)
{
    _saving = false;
    if (result.ok) {
        const QPointer<UserGroupsModel> guard(this);
        const auto generation = _generation + 1;
        back();
        if (guard && active() && _generation == generation && !_editing)
            emit saved();
        return;
    }
    _error = result.errorMessage.isEmpty() ? tr("Mattermost rejected the group update.") : result.errorMessage;
    emit changed();
}
}
