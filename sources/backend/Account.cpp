#include "Account.h"

#include "AccountManager.h"
#include "backend/AccountIdentity.h"
#include "backend/Backend.h"
#include "backend/SessionTokenStore.h"
#include <QLoggingCategory>
#ifdef MATTERLEAST_HAVE_GRAPHICS
#include "graphics/AvatarService.h"
#endif

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(accountRestoreLog, "mattermost.account.restore")
}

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

void Account::restoreSavedSession()
{
    const auto* configuration = record();
    if (!configuration || !configuration->hasConnectionIdentity())
        return;
    // Capture the strings before stateChanged can synchronously change layout.
    const QString server = configuration->serverBaseUrl;
    const QString login = configuration->loginName;
    qCInfo(accountRestoreLog) << "Starting session restoration for account" << id();
    Backend* candidate = createPendingBackend();
    if (!candidate)
        return;

    const QPointer<Account> guard(this);
    const QPointer<Backend> session(candidate);
    SessionTokenStore::read(this, server, login,
        [guard, session, server, login](SessionTokenStore::ReadStatus status,
                                       const QString& token) {
        if (!guard || !session || guard->pendingBackend() != session.data())
            return;
        qCInfo(accountRestoreLog) << "Saved session keyring lookup for account"
            << guard->id()
            << (status == SessionTokenStore::ReadStatus::Found ? "found"
                : status == SessionTokenStore::ReadStatus::NotFound
                    ? "not-found" : "unavailable");
        if (status != SessionTokenStore::ReadStatus::Found) {
            // A locked keyring is not a missing credential.
            guard->restoreFailed(status != SessionTokenStore::ReadStatus::NotFound);
            return;
        }

        BackendLoginData credentials;
        credentials.domain = server;
        credentials.username = login;
        credentials.token = token;
        qCInfo(accountRestoreLog) << "Verifying saved session for account" << guard->id();
        session->login(credentials, [guard, session](const QString& token) {
            if (!guard || !session || guard->pendingBackend() != session.data())
                return;
            if (token.isEmpty()) {
                const bool transient = session->lastLoginFailureTransient();
                qCWarning(accountRestoreLog)
                    << "Saved session verification did not succeed for account"
                    << guard->id() << "transient" << transient;
                guard->restoreFailed(transient);
                return;
            }
            const auto* configuration = guard->record();
            if (!configuration || accountIdentityKey(
                    configuration->serverBaseUrl, configuration->serverUserId)
                    != accountIdentityKey(session->networkSession().host(),
                                           session->getLoginUser().id)) {
                qCWarning(accountRestoreLog)
                    << "Saved credentials resolved to a different remote identity for account"
                    << guard->id();
                guard->restoreFailed(false);
                return;
            }
            if (!guard->_manager->adoptAuthenticated(session.data(), configuration->loginName,
                    configuration->name, guard->id(), false)) {
                qCWarning(accountRestoreLog)
                    << "Verified session could not be adopted for account" << guard->id();
                guard->restoreFailed(false);
                return;
            }
            qCInfo(accountRestoreLog) << "Session restored for account" << guard->id();
        });
    });
}

void Account::restoreFailed(bool retryable)
{
    cancelPending(retryable ? AccountConnectionState::Unavailable
                            : AccountConnectionState::AuthenticationRequired);
    _manager->accountRestoreFailed(this, retryable);
}

void Account::observeBackend()
{
    auto* session = backend();
    if (!session)
        return;
    connect(session, &Backend::authenticationExpired, this, [this, session] {
        if (backend() == session)
            _manager->requestLogout(*session, true);
    });
    connect(session, &Backend::serverVersionChanged, this, [this, session] {
        if (backend() == session)
            _manager->rebuildModel();
    });
    connect(session, &Backend::onWebSocketConnectionStateChanged, this,
        [this, session](WebSocketConnector::ConnectionState state) {
        if (backend() != session)
            return;
        if (state == WebSocketConnector::ConnectionState::WaitingForReconnect)
            _manager->scheduleRetry(id(), AccountManager::RetryKind::WebSocket);
        else if (state == WebSocketConnector::ConnectionState::Connecting)
            _manager->cancelRetry(id(), false);
        else if (state == WebSocketConnector::ConnectionState::Disconnected)
            _manager->cancelRetry(id());
    });
    connect(session, &Backend::realtimeStreamConfirmed, this,
        [this, session](bool isReconnect, bool continuityVerified) {
        if (backend() != session)
            return;
        _manager->cancelRetry(id());
        if (!isReconnect || !_manager->activeProfileAccountIds().contains(id()))
            return;
        if (continuityVerified)
            session->reconcileAfterReliableReplay();
        else
            _manager->reloadSessionAfterReplayGap(id());
    });
    if (session->webSocketConnectionState()
        == WebSocketConnector::ConnectionState::WaitingForReconnect)
        _manager->scheduleRetry(id(), AccountManager::RetryKind::WebSocket);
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
