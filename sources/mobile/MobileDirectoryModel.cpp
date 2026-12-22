// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include "MobileDirectoryModel.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/ChannelMemberDirectory.h"
#include "backend/PublicChannelDirectory.h"
#include "backend/ChannelNamePolicy.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"
#include <QTimer>

namespace Mattermost {
MobileDirectoryModel::MobileDirectoryModel(QObject* parent) : VirtualListModel(parent) {}
MobileDirectoryModel::~MobileDirectoryModel() = default;

QString MobileDirectoryModel::status() const
{
    if (!_error.isEmpty()) return _error;
    if (_opening) return tr("Opening channel…");
    if (_channels && _channels->failed()) return tr("Could not load channels. Retry.");
    if (busy() || (_channels && _channels->searching())) return tr("Loading…");
    if (_mode != None && logicalCount() == 0) return tr("No results");
    return {};
}

QString MobileDirectoryModel::accountId() const { return _owner ? _owner->id() : QString(); }
QString MobileDirectoryModel::teamId() const { return _team ? _team->id : QString(); }
Account* MobileDirectoryModel::owner() const { return _owner.data(); }
BackendChannel* MobileDirectoryModel::memberChannel() const { return _memberChannel.data(); }

bool MobileDirectoryModel::canAddMembers() const
{
    return _members && _members->canAddMembers();
}

int MobileDirectoryModel::logicalCount() const
{
    return _channels ? _channels->itemCount() : _members ? _members->itemCount() : 0;
}

int MobileDirectoryModel::logicalIndex(const QString& key) const
{
    bool ok = false;
    const int index = key.toInt(&ok);
    return ok && index >= 0 && index < logicalCount() ? index : -1;
}

void MobileDirectoryModel::resetProjection()
{
    _statusWatch.reset();
    ++_generation;
    _lastDemand = {};
    _requestPending = false;
    _opening = false;
    _error.clear();
    reconcile({});
    _tail = false;
    _offset = 0;
    _geometry.reset(0, estimatedItemHeight());
    publishGeometry({});
    emit changed();
}

void MobileDirectoryModel::clear()
{
    disconnect(_creationSessionConnection);
    disconnect(_creationTeamConnection);
    // Disconnection precedes deferred destruction: retirement can be emitted
    // from a source callback. Never destroy the emitter on its own stack.
    if (_channels) {
        disconnect(_channels.data(), nullptr, this, nullptr);
        _channels->deleteLater();
        _channels.clear();
    }
    if (_members) {
        disconnect(_members.data(), nullptr, this, nullptr);
        _members->deleteLater();
        _members.clear();
    }
    _owner.clear();
    _team.clear();
    _memberChannel.clear();
    _mode = None;
    _title.clear();
    _search.clear();
    resetProjection();
}

void MobileDirectoryModel::openChannels(Account& owner, BackendTeam& team)
{
    clear();
    if (!owner.backend()) return;
    _owner = &owner;
    _mode = Channels;
    _team = &team;
    _title = tr("Public channels · %1").arg(team.display_name);
    _channels = new PublicChannelDirectory(*owner.backend(), team, this);
    auto* source = _channels.data();
    connect(source, &PublicChannelDirectory::resetting, this, &MobileDirectoryModel::resetProjection);
    connect(source, &PublicChannelDirectory::itemCountChanged, this, &MobileDirectoryModel::countChanged);
    connect(source, &PublicChannelDirectory::rangeAvailable, this, [this] { scheduleRefresh(); });
    connect(source, &PublicChannelDirectory::rangeFinished, this, &MobileDirectoryModel::finished);
    connect(source, &PublicChannelDirectory::memberCountsChanged, this, [this] { scheduleRefresh(); });
    connect(source, &PublicChannelDirectory::stateChanged, this, [this] { emit changed(); });
    connect(source, &PublicChannelDirectory::retired, this, &MobileDirectoryModel::clear);
    countChanged(source->itemCount());
}

void MobileDirectoryModel::openCreation(Account& owner, BackendTeam& team)
{
    clear();
    if (!owner.backend()) return;
    _owner = &owner;
    _team = &team;
    _mode = Creation;
    _title = team.display_name;
    _creationSessionConnection = connect(&owner, &Account::sessionChanged, this, [this] { clear(); });
    _creationTeamConnection = connect(&team, &QObject::destroyed, this, [this] { clear(); });
    emit changed();
}

void MobileDirectoryModel::openMembers(Account& owner, BackendChannel& channel)
{
    clear();
    if (!owner.backend()) return;
    _owner = &owner;
    _mode = Members;
    _memberChannel = &channel;
    _title = tr("Members · %1").arg(channel.display_name);
    _members = new ChannelMemberDirectory(*owner.backend(), channel, this);
    auto* source = _members.data();
    connect(source, &ChannelMemberDirectory::resetting, this, &MobileDirectoryModel::resetProjection);
    connect(source, &ChannelMemberDirectory::itemCountChanged, this, &MobileDirectoryModel::countChanged);
    connect(source, &ChannelMemberDirectory::rangeAvailable, this, [this] { scheduleRefresh(); });
    connect(source, &ChannelMemberDirectory::rangeFinished, this, &MobileDirectoryModel::finished);
    connect(source, &ChannelMemberDirectory::addPermissionChanged, this, [this] { emit changed(); });
    connect(source, &ChannelMemberDirectory::rolesChanged, this, [this] { scheduleRefresh(); });
    connect(source, &ChannelMemberDirectory::roleChangeFailed, this, [this](const QString& error) {
        _error = error; emit changed();
    });
    connect(source, &ChannelMemberDirectory::removalChanged, this, [this] { scheduleRefresh(); });
    connect(source, &ChannelMemberDirectory::removalFailed, this, [this](const QString& error) {
        _error = error.isEmpty() ? tr("Could not remove the member.") : error;
        emit changed();
    });
    connect(source, &ChannelMemberDirectory::retired, this, &MobileDirectoryModel::clear);
    source->start();
    emit changed();
}

void MobileDirectoryModel::countChanged(int count)
{
    count = qMax(0, count);
    const int old = _geometry.size();
    if (count > old) {
        // A growing directory is not a live message tail. Preserve the old
        // visible row when its speculative page count expands.
        _tail = false;
        insertGeometry(old, count - old);
    }
    else if (count < old)
        removeGeometry(count, old - count);
    else
        scheduleRefresh();
    emit changed();
}

void MobileDirectoryModel::finished(int first, int last)
{
    if (!_requestPending || _lastDemand.first != first || _lastDemand.last != last)
        return;
    _requestPending = false;
    // Do not retry failed demand on completion. A new viewport window or
    // explicit Retry is the next demand trigger.
    scheduleRefresh();
    emit changed();
}

QVariantMap MobileDirectoryModel::payload(int index) const
{
    if (_channels) {
        const auto* channel = _channels->channelAt(index);
        if (!channel) return {};
        const bool joined = _channels->isJoined(*channel);
        return {{"id", channel->id}, {"title", channel->display_name},
            {"detail", channel->purpose}, {"joined", joined},
            {"count", channel->member_count}};
    }
    if (_members) {
        const auto* user = _members->userAt(index);
        if (!user) return {};
        const auto role = _members->roleState(user->id);
        QString label;
        switch (role.kind) {
        case ChannelMemberRoleState::Kind::Member: label = tr("Member"); break;
        case ChannelMemberRoleState::Kind::Guest: label = tr("Guest"); break;
        case ChannelMemberRoleState::Kind::ChannelAdmin: label = tr("Channel admin"); break;
        case ChannelMemberRoleState::Kind::SystemAdmin: label = tr("System admin"); break;
        default: break;
        }
        return {{"id", user->id}, {"title", user->getDisplayName()},
            {"detail", QStringLiteral("@") + user->username}, {"presence", user->status},
            {"emoji", UserCustomStatus::name(*user)}, {"statusText", UserCustomStatus::text(*user)},
            {"role", label}, {"admin", role.admin}, {"editable", role.editable},
            {"pending", role.pending}, {"channelRoleAction", role.contextAction},
            {"canRemove", _members->canRemoveMember(user->id)}, {"removalPending", _members->removalPending(user->id)}};
    }
    return {};
}

void MobileDirectoryModel::refresh(Refresh)
{
    if (_mode == None) return;
    // A reset can occur before the source publishes its new count.
    if (_geometry.size() != logicalCount()) return;
    const auto desired = desiredRange();
    QVector<Row> rows;
    QSet<const BackendUser*> users;
    bool missing = false;
    for (int i : materializationIndices(desired)) {
        auto data = payload(i);
        if (data.isEmpty()) {
            missing |= desired.contains(i);
            continue;
        }
        if (_members) {
            if (const auto* user = _members->userAt(i)) users.insert(user);
        }
        rows.append({QString::number(i), _geometry.prefixHeight(i), std::move(data)});
    }
    _statusWatch.update(users, [this] { scheduleRefresh(); });
    reconcile(rows);
    if (!desired.isValid() || _requestPending || !missing || desired == _lastDemand)
        return;
    _lastDemand = desired;
    _requestPending = true;
    emit changed();
    if (_channels) _channels->requestRange(desired.first, desired.last);
    else if (_members) _members->requestRange(desired.first, desired.last);
}

void MobileDirectoryModel::search(const QString& text)
{
    if (_opening) return;
    _error.clear();
    _search = text.trimmed();
    if (_channels) _channels->setSearchText(_search);
    else if (_members) _members->setSearchText(_search);
}

void MobileDirectoryModel::retry()
{
    if (busy()) return;
    _error.clear();
    if (!_search.isEmpty()) {
        search(_search);
        return;
    }
    _lastDemand = {};
    scheduleRefresh();
    emit changed();
}

void MobileDirectoryModel::activate(const QString& key, const QString& id)
{
    if (!_channels || !_owner || _opening) return;
    auto* channel = _channels->channelAt(logicalIndex(key));
    if (!channel || channel->id != id) return;
    const auto generation = _generation;
    const auto accountId = _owner->id();
    const QPointer<MobileDirectoryModel> guard(this);
    // Existing source owns join/admission and reports success or failure.
    _opening = true;
    _error.clear();
    emit changed();
    _channels->openChannel(*channel, [guard, generation, accountId](const QString& selected) {
        if (!guard || guard->_generation != generation || !guard->_opening) return;
        guard->_opening = false;
        if (selected.isEmpty()) guard->_error = guard->tr("Could not join or open channel.");
        emit guard->changed();
        if (!selected.isEmpty()) emit guard->channelSelected(accountId, selected);
    });
}

QString MobileDirectoryModel::generateName(const QString& displayName) const
{
    return generatedChannelName(displayName);
}

bool MobileDirectoryModel::validName(const QString& name) const
{
    return validChannelUrlName(name);
}

void MobileDirectoryModel::createChannel(const QString& displayName, const QString& name,
                                         const QString& purpose, const QString& topic, bool privateChannel)
{
    if (_mode != Creation || !_owner || !_team || !_owner->backend() || _opening
        || !validChannelDisplayName(displayName) || !validChannelUrlName(name) || topic.size() > 1024)
        return;
    const auto generation = _generation;
    const auto accountId = _owner->id();
    const QPointer<MobileDirectoryModel> guard(this);
    _opening = true;
    _error.clear();
    emit changed();
    _owner->backend()->createChannel(*_team, name, displayName.trimmed(), purpose, privateChannel,
        [guard, generation, accountId](BackendChannel& channel) {
            if (!guard || guard->_generation != generation || !guard->_opening) return;
            guard->_opening = false;
            emit guard->changed();
            emit guard->channelSelected(accountId, channel.id);
        }, [guard, generation](const QString& error) {
            if (!guard || guard->_generation != generation || !guard->_opening) return;
            guard->_opening = false;
            guard->_error = error;
            emit guard->changed();
        }, topic);
}

void MobileDirectoryModel::setAdmin(const QString& key, const QString& id, bool admin)
{
    if (!_members || _members->userIdAt(logicalIndex(key)) != id || id.isEmpty())
        return;
    const auto role = _members->roleState(id);
    if (role.contextAction && !role.pending && role.admin != admin)
        _members->setMemberRole(id, admin);
}
void MobileDirectoryModel::removeMember(const QString& key, const QString& id)
{
    if (!_members || id.isEmpty() || _members->userIdAt(logicalIndex(key)) != id) return;
    _members->removeMember(id);
}

}
