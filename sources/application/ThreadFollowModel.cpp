// SPDX-License-Identifier: MIT
#include "ThreadFollowModel.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/FollowingModel.h"
#include "backend/Storage.h"
#include "backend/ThreadFollowService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"

namespace Mattermost {

bool ThreadFollowModel::canToggle() const
{
    return _known && _session && !_session->networkSession().retired()
        && !ThreadFollowService::instance(*_session).followUpdatePending(_root);
}

QString ThreadFollowModel::teamFor(Account& account, const BackendChannel& channel,
                                   const QString& root, const QString& teamContext)
{
    if (channel.team)
        return channel.team->id;
    if (const auto* entry = root.isEmpty() ? nullptr : account.following().findEntry(channel.id, root);
        entry && account.storage()->getTeamById(entry->teamId))
        return entry->teamId;
    return account.storage()->getTeamById(teamContext) ? teamContext : QString();
}

void ThreadFollowModel::bind(Backend* session, const QString& team, const QString& root)
{
    if (session && (team.isEmpty() || root.isEmpty() || session->networkSession().retired()
        || !session->getStorage().getTeamById(team)))
        session = nullptr;
    if (session ? _session == session && _team == team && _root == root && (_known || _loading) : !_scope)
        return;
    delete _scope;
    _scope = nullptr;
    _session = session;
    _known = _following = _loading = false;
    _team = session ? team : QString();
    _root = session ? root : QString();
    if (!session) {
        emit changed();
        return;
    }

    _loading = true;
    _scope = new QObject(this);
    connect(session, &Backend::sessionEnding, _scope, [this] { clear(); });
    connect(session, &Backend::onRealtimeRecovered, _scope, [this, team, root] {
        _known = _loading = false;
        bind(_session, team, root);
    }, Qt::QueuedConnection);
    connect(session, &QObject::destroyed, _scope, [this] { clear(); });
    auto& service = ThreadFollowService::instance(*session);
    connect(&service, &ThreadFollowService::followUpdateChanged, _scope, [this](const QString& root) {
        if (root == _root)
            emit changed();
    });
    connect(&service, &ThreadFollowService::membershipResolved, _scope,
        [this](const QString& changedRoot, bool following) {
            // The authenticated user/session and root identify the subscription.
            // A teamless conversation can be open from more than one team.
            if (changedRoot != _root || (_known && _following == following))
                return;
            _known = true; // An event supersedes the initial GET.
            _loading = false;
            _following = following;
            emit changed();
        });
    const QPointer<QObject> scope(_scope);
    const QPointer<ThreadFollowModel> guard(this);
    service.queryFollowing(team, root, [guard, scope](std::optional<bool> following) {
        if (!guard || !scope || guard->_known)
            return;
        guard->_loading = false;
        guard->_known = following.has_value();
        guard->_following = following.value_or(false);
        emit guard->changed();
    });
    if (guard && scope && guard->_loading)
        emit guard->changed();
}

void ThreadFollowModel::toggle()
{
    if (!canToggle())
        return;
    const QPointer<QObject> scope(_scope);
    const QPointer<ThreadFollowModel> guard(this);
    ThreadFollowService::instance(*_session).setFollowing(_team, _root, !_following,
        [guard, scope](bool success) {
            if (guard && scope && !success)
                emit guard->failed();
        });
}

}
