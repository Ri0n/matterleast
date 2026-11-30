#pragma once

#include <memory>
#include <functional>

#include <QObject>
#include <QPointer>
#include <QString>

#include "workspaces/AccountConnectionState.h"
#include "workspaces/WorkspaceLayout.h"

namespace Mattermost {
class Backend;
class BackendLoginData;
class Storage;
class AccountManager;
#ifdef MATTERLEAST_HAVE_GRAPHICS
class AvatarService;
#endif

// Durable account identity with an optional network session. Account remains
// alive when its Backend is absent, disconnected or being authenticated.
class Account final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(int connectionState READ connectionStateInt NOTIFY stateChanged)
public:
    Account(const QString& id, AccountManager* manager);
    ~Account() override;

    // Resolve only an adopted live session, never a pending login candidate.
    static Account* fromBackend(const Backend& backend);
#ifdef MATTERLEAST_HAVE_GRAPHICS
    AvatarService* avatars() const { return _avatars.get(); }
#endif

    QString id() const { return _accountId; }
    const WorkspaceLayout::Account* record() const;
    Backend* backend() const;
    // Null before the first successful authentication. A disconnected account
    // retains its last authenticated snapshot, independent of Backend lifetime.
    Storage* storage() const { return _storage.get(); }
    Backend* pendingBackend() const;
    // Login is a transition of an existing Account, not a registration.
    enum class CredentialError { None, InvalidServer, MissingCredentials };
    static CredentialError validateCredentials(const BackendLoginData& credentials);
    void cancelLogin();
    enum class TokenPersistence { BestEffort, AlreadyStored, Required };
    void login(const BackendLoginData& credentials, const QString& displayName,
               std::function<void(bool, QString)> done = {},
               TokenPersistence persistence = TokenPersistence::BestEffort);
    // Transitional split login for the synchronous credential editor/tests.
    Backend* beginLogin();
    bool finishLogin(QString loginName, QString displayName, bool persistToken = true);
    AccountConnectionState state() const { return _state; }
    int connectionStateInt() const { return static_cast<int>(_state); }

signals:
    void stateChanged();
    void loginNetworkError(uint32_t number, const QString& text);
    void loginHttpError(uint32_t number, const QString& text);

private:
    friend class AccountManager;
    void setState(AccountConnectionState state);
    Backend* createPendingBackend();
    void restoreSavedSession();
    void restoreFailed(bool retryable);
    void observeBackend();
    void cancelPending(AccountConnectionState nextState);
    void suspendBackend();
    void releaseBackend();
    void clearSessionServices();

    const QString _accountId;
    AccountManager* const _manager;
    AccountConnectionState _state = AccountConnectionState::Disconnected;
    std::shared_ptr<Storage> _storage;
    QPointer<Backend> _pending;
    QPointer<Backend> _backend;
#ifdef MATTERLEAST_HAVE_GRAPHICS
    std::unique_ptr<AvatarService> _avatars;
#endif
};

} // namespace Mattermost
