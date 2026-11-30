#include "Account.h"

#include "AccountManager.h"
#include "backend/Backend.h"
#ifdef MATTERLEAST_HAVE_GRAPHICS
#include "graphics/AvatarService.h"
#endif

namespace Mattermost {

Account::Account(const QString& id, AccountManager* manager)
    : QObject(manager)
    , _accountId(id)
    , _manager(manager)
{
}

Account::~Account() = default;

Account* Account::fromBackend(const Backend& backend)
{
    auto* account = qobject_cast<Account*>(backend.parent());
    return account && account->backend() == &backend ? account : nullptr;
}

const WorkspaceLayout::Account* Account::record() const
{
    return _manager->layout().account(_accountId);
}

Backend* Account::backend() const
{
    return _backend.data();
}

Backend* Account::pendingBackend() const
{
    return _pending.data();
}

void Account::setState(AccountConnectionState state)
{
    if (_state == state)
        return;
    _state = state;
    emit stateChanged();
}

Backend* Account::createPendingBackend()
{
    if (_pending || _backend)
        return nullptr;
    _pending = new Backend(this);
    setState(AccountConnectionState::Connecting);
    return _pending.data();
}

void Account::cancelPending(AccountConnectionState nextState)
{
    QPointer<Backend> discarded = _pending;
    _pending.clear();
    if (discarded) {
        if (discarded->loggedIn())
            discarded->reset();
        else
            discarded->cancelPendingLogin();
        // The login callback may still be on the current stack.
        discarded->deleteLater();
    }
    setState(nextState);
}

bool Account::adoptBackend(Backend* backend)
{
    if (!backend || _backend || !backend->loggedIn())
        return false;
    if (_pending && _pending != backend)
        return false;
    auto* owner = qobject_cast<Account*>(backend->parent());
    if (!owner || owner->pendingBackend() != backend)
        return false;
    owner->_pending.clear();
    if (owner != this) {
        // A separately authenticated candidate resolved to an existing
        // account. Transfer only after the manager verified the identity.
        backend->setParent(this);
        owner->deleteLater();
    }
    // Authentication and identity checks have completed. Keep the candidate's
    // canonical objects at their existing addresses while taking ownership of
    // the snapshot. The retired session retains its own Storage lease until
    // its deferred deletion, even if another candidate is adopted meanwhile.
    _storage = backend->_storage;
    _backend = backend;
#ifdef MATTERLEAST_HAVE_GRAPHICS
    _avatars = std::make_unique<AvatarService>(*backend);
#endif
    setState(AccountConnectionState::Connected);
    return true;
}

void Account::clearSessionServices()
{
#ifdef MATTERLEAST_HAVE_GRAPHICS
    _avatars.reset();
#endif
}

void Account::suspendBackend()
{
    if (_backend)
        _backend->suspendSession();
}

void Account::releaseBackend()
{
    clearSessionServices();
    QPointer<Backend> released = _backend;
    _backend.clear();
    if (released)
        released->deleteLater();
}

} // namespace Mattermost
