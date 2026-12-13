// SPDX-License-Identifier: MIT
#include "MobileUserPicker.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/UserDiscovery.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"
#include <QScopedValueRollback>
#include <QTimer>

namespace Mattermost {
MobileUserPicker::MobileUserPicker(QObject* parent) : QObject(parent) {}
MobileUserPicker::~MobileUserPicker() = default;
QString MobileUserPicker::accountId() const { return _owner ? _owner->id() : QString(); }
bool MobileUserPicker::active() const { return _source && _source->active() && _owner && _session; }

QVariantList MobileUserPicker::selected() const
{
    QVariantList result;
    if (!_owner) return result;
    QStringList ids(_selected.cbegin(), _selected.cend());
    ids.sort();
    for (const auto& id : ids) {
        const auto* user = _owner->storage()->getUserById(id);
        if (user) result.append(QVariantMap{{"id", id}, {"label", user->getDisplayName()}});
    }
    return result;
}

void MobileUserPicker::clear()
{
    _statusWatch.reset();
    ++_generation;
    _batch.reset(); // stops the unsent suffix of an invitation batch
    if (_source) {
        disconnect(_source.data(), nullptr, this, nullptr);
        _source->deactivate();
        _source->deleteLater();
        _source.clear();
    }
    if (_channel) disconnect(_channel.data(), nullptr, this, nullptr);
    if (_owner) disconnect(_owner.data(), nullptr, this, nullptr);
    _owner.clear();
    _session.clear();
    _channel.clear();
    _selected.clear();
    _disabled.clear();
    _candidates.clear();
    _groups.clear();
    _openable.clear();
    _rows.clear();
    _status.clear();
    _busy = false;
    emit changed();
}

void MobileUserPicker::open(Account& account, BackendChannel* channel)
{
    clear();
    if (!account.backend()) return;
    if (channel && (!channel->team || account.storage()->getChannelById(channel->id) != channel))
        return;
    _owner = &account;
    _session = account.backend();
    _channel = channel;
    UserSearchOptions options;
    options.limit = 50;
    if (channel) {
        options.teamId = channel->team->id;
        options.notInChannelId = channel->id;
        for (auto it = channel->members.cbegin(); it != channel->members.cend(); ++it)
            _disabled.insert(it.key());
        connect(channel, &BackendChannel::onLeave, this, &MobileUserPicker::clear);
        connect(channel, &QObject::destroyed, this, &MobileUserPicker::clear);
    }
    connect(&account, &Account::retainedDataClearing, this, &MobileUserPicker::clear);
    connect(&account, &Account::sessionChanged, this, [this](Backend* session) {
        if (session != _session.data()) clear();
    });
    _source = new UserDiscovery(*_session, options,
        channel ? UserDiscovery::Mode::ChannelMembers : UserDiscovery::Mode::ConversationPicker, this);
    connect(_source.data(), &UserDiscovery::retired, this, &MobileUserPicker::clear);
    connect(_source.data(), &UserDiscovery::resultsChanged, this, &MobileUserPicker::rebuild);
    connect(_source.data(), &UserDiscovery::groupParticipantsChanged, this, &MobileUserPicker::rebuild);
    connect(_source.data(), &UserDiscovery::membersIdentified, this, [this](const QSet<QString>& ids) {
        _disabled.unite(ids);
        _selected.subtract(ids);
        rebuild();
    });
    rebuild();
}

void MobileUserPicker::rebuild()
{
    if (!active()) return;
    // Group hydration can emit synchronously during project(). Never recurse
    // into the same projection; replay once on the next event-loop turn.
    if (_rebuilding) {
        if (!_rebuildQueued) {
            _rebuildQueued = true;
            QTimer::singleShot(0, this, [this] {
                _rebuildQueued = false;
                rebuild();
            });
        }
        return;
    }
    QScopedValueRollback<bool> guard(_rebuilding, true);
    const auto projection = _source->project(_selected, _disabled);
    QVariantList rows;
    QSet<const BackendUser*> users;
    _candidates.clear();
    _groups.clear();
    _openable.clear();
    for (const auto& candidate : projection.users) {
        const auto* user = candidate.user;
        if (!user || user->delete_at) continue;
        users.insert(user);
        const bool disabled = candidate.disabled || _disabled.contains(user->id);
        if (!disabled) _candidates.insert(user->id);
        const auto actions = UserDiscovery::actions(_selected, candidate.conversationId,
            QStringList{user->id}, user->id);
        const bool open = !inviting() && !disabled && actions.open;
        if (open) _openable.insert(candidate.conversationId);
        rows.append(QVariantMap{{"id", user->id}, {"label", user->getDisplayName()},
            {"detail", QStringLiteral("@") + user->username}, {"group", false},
            {"presence", user->status}, {"emoji", UserCustomStatus::name(*user)},
            {"statusText", UserCustomStatus::text(*user)},
            {"selected", _selected.contains(user->id)}, {"disabled", disabled},
            {"conversation", candidate.conversationId}, {"open", open}});
    }
    if (!inviting()) {
        for (const auto& group : projection.groups) {
            _groups.insert(group.id);
            const auto actions = UserDiscovery::actions(_selected, group.id, group.participants, {});
            if (actions.open) _openable.insert(group.id);
            rows.append(QVariantMap{{"id", group.id}, {"label", group.displayName},
                {"detail", tr("Group conversation")}, {"group", true},
                {"conversation", group.id}, {"open", actions.open}});
        }
    }
    _statusWatch.update(users, [this] { rebuild(); });
    _rows = std::move(rows);
    emit changed();
}

void MobileUserPicker::search(const QString& text)
{
    if (!active() || _busy) return;
    _status.clear();
    _source->setSearchText(text);
}

void MobileUserPicker::toggle(const QString& id)
{
    if (!active() || _busy) return;
    if (_selected.remove(id)) {
        rebuild();
        return;
    }
    if (!_candidates.contains(id) || _disabled.contains(id)) return;
    if (!inviting() && _selected.size() >= UserDiscovery::MaxRemoteGroupParticipants) {
        fail(tr("Too many participants."));
        return;
    }
    _selected.insert(id);
    _status.clear();
    rebuild();
}

void MobileUserPicker::openExisting(const QString& id)
{
    if (!active() || inviting() || _busy || !_openable.contains(id)) return;
    const auto* channel = _owner->storage()->getChannelById(id);
    if (!channel || channel->delete_at || _owner->storage()->channelMembershipUnconfirmed(id)) {
        fail(tr("Conversation is not available."));
        return;
    }
    emit channelSelected(_owner->id(), id);
}

void MobileUserPicker::useGroup(const QString& id)
{
    if (!active() || inviting() || _busy || !_groups.contains(id)) return;
    auto* channel = _owner->storage()->getChannelById(id);
    if (!channel || channel->type != BackendChannel::groupChannel) return;
    _busy = true;
    emit changed();
    const auto generation = _generation;
    const QPointer<MobileUserPicker> guard(this);
    _source->ensureGroupParticipants(*channel, [guard, generation, id] {
        if (!guard || !guard->active() || guard->_generation != generation) return;
        guard->_busy = false;
        auto* current = guard->_owner->storage()->getChannelById(id);
        if (!current || current->type != BackendChannel::groupChannel) {
            guard->fail(guard->tr("Group no longer available."));
            return;
        }
        const auto participants = guard->_source->participantIdsForChannel(*current);
        if (participants.isEmpty() || participants.size() > UserDiscovery::MaxRemoteGroupParticipants) {
            guard->fail(guard->tr("Could not load group participants."));
            return;
        }
        guard->_selected = QSet<QString>(participants.cbegin(), participants.cend());
        guard->_status.clear();
        guard->rebuild();
    });
}

void MobileUserPicker::fail(const QString& error)
{
    _busy = false;
    _status = error.isEmpty() ? tr("Operation failed.") : error;
    emit changed();
}

void MobileUserPicker::submit()
{
    if (!active() || _busy || _selected.isEmpty()) return;
    if (!inviting()) {
        // Only exact matches are marked open by UserDiscovery::actions
        // when participants are selected. Do not POST an existing GM.
        for (const auto& id : _openable) {
            const auto* channel = _owner->storage()->getChannelById(id);
            if (channel && !channel->delete_at && !_owner->storage()->channelMembershipUnconfirmed(id)) {
                openExisting(id);
                return;
            }
        }
    } else {
        // Membership may have changed since the search response.
        for (auto it = _channel->members.cbegin(); it != _channel->members.cend(); ++it)
            _disabled.insert(it.key());
        _selected.subtract(_disabled);
        if (_selected.isEmpty()) {
            _status = tr("Selected users are already members.");
            rebuild();
            return;
        }
    }
    QStringList ids(_selected.cbegin(), _selected.cend());
    ids.sort();
    _busy = true;
    _status.clear();
    emit changed();
    const auto generation = _generation;
    const QPointer<MobileUserPicker> guard(this);
    if (!inviting()) {
        // Reuse exact existing matches through the shared create dispatch.
        // The server canonicalizes the group participant set.
        _source->createConversation(ids,
            [guard, generation](const QString& id) {
                if (!guard || !guard->active() || guard->_generation != generation) return;
                guard->_busy = false;
                emit guard->changed();
                emit guard->channelSelected(guard->_owner->id(), id);
            }, [guard, generation](const QString& error) {
                if (guard && guard->_generation == generation) guard->fail(error);
            });
        return;
    }
    // Recheck the same effective permission at submission, not merely
    // the earlier visibility of the Add button.
    _session->canAddChannelMembers(*_channel, [guard, generation, ids](bool allowed) {
        if (!guard || !guard->active() || guard->_generation != generation || !guard->_channel)
            return;
        if (!allowed) {
            guard->fail(guard->tr("You no longer have permission to add members."));
            return;
        }
        guard->_batch = std::make_unique<QObject>();
        guard->_session->addChannelMembers(*guard->_channel, ids, *guard->_batch,
            [guard, generation](const QString& id) {
                if (!guard || guard->_generation != generation) return;
                guard->_selected.remove(id);
                guard->_disabled.insert(id);
                guard->rebuild();
            }, [guard, generation](bool success, const QString& error) {
                if (!guard || guard->_generation != generation) return;
                guard->_busy = false;
                guard->_status = success ? guard->tr("Members added.") : error;
                guard->rebuild();
            });
    });
}
}
