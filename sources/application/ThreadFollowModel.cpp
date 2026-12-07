// SPDX-License-Identifier: MIT
#include "ThreadFollowModel.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/ThreadFollowService.h"

namespace Mattermost {

bool ThreadFollowModel::canToggle() const
{
    return _known && !_busy && _session && !_session->networkSession().retired();
}

void ThreadFollowModel::bind(Backend* session, const QString& team, const QString& root)
{
    if (session && (team.isEmpty() || root.isEmpty() || session->networkSession().retired()
        || !session->getStorage().getTeamById(team)))
        session = nullptr;
    if (session ? _session == session && _team == team && _root == root : !_scope)
        return;
    delete _scope;
    _scope = nullptr;
    _session = session;
    _known = _following = _busy = false;
    _team = session ? team : QString();
    _root = session ? root : QString();
    if (!session) {
        emit changed();
        return;
    }

    _scope = new QObject(this);
    connect(session, &Backend::sessionEnding, _scope, [this] { clear(); });
    connect(session, &QObject::destroyed, _scope, [this] { clear(); });
    auto& service = ThreadFollowService::instance(*session);
    connect(&service, &ThreadFollowService::followingChanged, _scope,
        [this](const QString& changedTeam, const QString& changedRoot, bool following) {
            if (changedTeam != _team || changedRoot != _root || (_known && _following == following))
                return;
            _known = true; // An event supersedes the initial GET.
            _following = following;
            emit changed();
        });
    const QPointer<QObject> scope(_scope);
    const QPointer<ThreadFollowModel> guard(this);
    service.queryFollowing(team, root, [guard, scope](bool following) {
        if (!guard || !scope || guard->_known)
            return;
        guard->_known = true;
        guard->_following = following;
        emit guard->changed();
    });
    if (guard && scope && !guard->_known)
        emit guard->changed();
}

void ThreadFollowModel::toggle()
{
    if (!canToggle())
        return;
    const QPointer<QObject> scope(_scope);
    const QPointer<ThreadFollowModel> guard(this);
    _busy = true;
    // The transport publishes the confirmed membership event before completion.
    // Keep an outstanding mutation busy even if another event arrives.
    ThreadFollowService::instance(*_session).setFollowing(_team, _root, !_following,
        [guard, scope](bool success) {
            if (!guard || !scope)
                return;
            guard->_busy = false;
            emit guard->changed();
            if (guard && scope && !success)
                emit guard->failed();
        });
    if (guard && scope && guard->_busy)
        emit guard->changed();
}

}
