#pragma once

#include <optional>

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

#include "workspaces/AccountListModel.h"
#include "workspaces/WorkspaceTreeModel.h"
#include "workspaces/WorkspaceLayout.h"

// Qt 6 MOC registers the pointer types used by the account lifecycle signals.
// Their definitions must be visible before the first metatype completeness check.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
Q_MOC_INCLUDE("backend/Account.h")
Q_MOC_INCLUDE("backend/Backend.h")
#endif

namespace Mattermost {
class Account;
class Backend;
class ViewNavigationSession;
class BackendLoginData;

// Single owner of durable account QObjects and optional session Backends.
// WorkspaceLayout remains pure serializable configuration; Widgets and QML
// consume listModel() and signals, never mutate connection maps themselves.
class AccountManager final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* workspaceTreeModel READ workspaceTreeModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel* activeViewTabs READ activeViewTabs
               NOTIFY activeViewSessionChanged)
public:
    explicit AccountManager(QObject* parent = nullptr);
    ~AccountManager() override;

    bool load(const QByteArray& json, QString* error = nullptr);
    bool loadFromOptions(QString* error = nullptr);
    bool empty() const { return _layout.accounts.isEmpty(); }
    bool invalidCatalog() const { return _invalidCatalog; }
    const WorkspaceLayout& layout() const { return _layout; }
    AccountListModel& listModel() { return _listModel; }
    const AccountListModel& listModel() const { return _listModel; }
    QAbstractItemModel* workspaceTreeModel() { return &_treeModel; }
    // View session contains only semantic tab/history state, not duplicated
    // Backend or chat widgets. Views may share accounts freely.
    ViewNavigationSession* viewSession(const QString& viewId) const;
    void persistViewSessions() const;
    QAbstractItemModel* activeViewTabs() const;

    Account* account(const QString& id) const { return _byId.value(id, nullptr); }
    Account* accountForBackend(const Backend* backend) const;
    // Configured accounts in persisted catalog order, excluding unsaved forms.
    QVector<Account*> allAccounts() const;
    QVector<Backend*> registeredBackends() const;

    QString selectedAccountId() const { return _selectedId; }
    Backend* activeBackend() const;
    bool selectAccount(const QString& id);
    // Activate a named view. Only a profile change can alter connection
    // lifetimes: switching views within a profile leaves every session alive.
    bool activateView(const QString& viewId);
    QString activeViewId() const { return _layout.activeViewId; }
    void persist() const;
    // Commit edited profile/view topology atomically. Connection identity and
    // credentials are immutable here; account labels may be changed. All
    // network lifetime reconciliation remains owned by AccountManager.
    bool applyLayoutEdits(const WorkspaceLayout& proposed, QString* error = nullptr);

    // Runtime registration is immediate; only verified configuration is persisted.
    Account* createAccount();
    void discardUnconfiguredAccount(Account* account);
    // Transitional credential-editor/test adapter. Never transfers a Backend.
    Backend* createLoginBackend(const QString& accountId = {});

    // Snapshot of editable account metadata and the manager-owned login
    // candidate Account's Backend. The frontend releases it with discardCandidate()
    // when its editor closes; adopted sessions are no longer candidates.
    struct AccountEdit {
        QString server;
        QString login;
        QString displayName;
        QString serverUserId;
        bool connected = false;
        Backend* candidate = nullptr;
    };
    enum class AccountEditStatus { MetadataOnly, Authenticated, AlreadyConnected, Rejected };
    struct AccountEditResult {
        AccountEditStatus status = AccountEditStatus::Rejected;
        QString accountId;
    };
    std::optional<AccountEdit> beginAccountEdit(const QString& accountId);
    AccountEditResult finishAccountEdit(const QString& accountId, Backend* candidate,
                                        bool newCredentials, const QString& loginName,
                                        const QString& displayName);
    // Credential form closes before authentication; progress stays in the tree.
    void beginNewServerLogin(const BackendLoginData& credentials,
                             const QString& displayName = {});
    void discardCandidate(Backend* candidate);
    // Own all arguments before replacing _layout. Restoring existing accounts
    // passes QStrings referring to the old layout's Account records.
    Account* adoptAuthenticated(Backend* candidate, QString loginName,
                                QString displayName,
                                QString recoveryId = {},
                                bool persistToken = true);
    Backend* findAccount(const QString& server, const QString& userId) const;

    void restoreAccount(const QString& id);
    // Manual disconnect is transport/session suspension, not logout: leave
    // the keyring token untouched and skip automatic profile reconciliation.
    bool disconnectAccount(const QString& id);
    // Starts only accounts admitted by the active profile, including hidden
    // accounts in its other views. Unavailable sessions retry automatically
    // via the shared scheduler; confirmed auth failures require user action.
    void restoreActiveProfile();
    void cancelPendingRestore(const QString& id, AccountConnectionState status);
    // A platform connectivity/route change is a hint, not proof of reachability.
    // Call on the account manager's thread; keep all retry policy here.
    void onNetworkChanged();

    // Request retirement of a live session. The presentation acknowledges
    // only after releasing every dependent view of its Storage.
    bool requestLogout(Backend& backend, bool authenticationExpired = false);
    bool isRetiring(const Backend* backend) const;
    bool hasRetiringSessions() const { return !_retirements.isEmpty(); }
    void finishSessionRetirement(Account* account, Backend* backend);

signals:
    void accountRegistered(Backend* backend);
    void accountUnregistered(Backend* backend);
    void activeBackendChanged(Backend* backend);
    void accountConnected(Account* account, Backend* backend);
    void activeViewChanged(const QString& viewId);
    void activeViewSessionChanged();
    void layoutChanged();
    // Transport is stopped, but Storage remains intact until the frontend
    // acknowledges with finishSessionRetirement. Suspension keeps credentials.
    void sessionRetirementRequested(Account* account, Backend* backend);
    // Emitted only after a verified account's token is safely stored in
    // platform keychain. The migration layer may then drop old plaintext.
    void credentialsStored(const QString& server, const QString& loginName);

private:
    friend class Account;
    void accountRestoreFailed(Account* item, bool retryable);
    void saveAccountAlias(const QString& accountId, const QString& displayName);
    Account* ensureAccount(const QString& id);
    Account* findIdentity(const QString& server, const QString& userId) const;
    bool confirmIdentity(Account* account, const QString& server, const QString& userId,
                         const QString& loginName, const QString& displayName);
    void sessionStarted(Account* account, const QString& previousViewId);
    Account* loginCandidateOwner(const Backend* backend) const;
    void rebuildModel();
    void finishBackendRemoval(Account* account, Backend* backend);
    void prepareStop(Account* account, bool authenticationExpired);
    void finishStop(Account* account, bool authenticationExpired);
    void finishProfileSuspension(Account* account, Backend* backend);
    enum class RetirementPhase { Preparing, Suspension, Logout, Expired, Finishing };
    void requestSuspensionAcknowledgement(Account* account, Backend* backend);
    enum class RetryKind { SavedSession, WebSocket };
    struct PendingRetry { RetryKind kind; qint64 deadline; };
    void scheduleRetry(const QString& id, RetryKind kind);
    void cancelRetry(const QString& id, bool resetFailures = true);
    void armRetryTimer();
    void processRetries(bool force = false);
    void reloadSessionAfterReplayGap(const QString& id);
    bool applySelection(const QString& viewId, const QString& accountId);
    void reconcileActiveProfile();
    void ensureViewSessions();
    QStringList activeProfileAccountIds() const;

    QElapsedTimer _retryClock;
    QTimer _retryTimer;
    QHash<QString, PendingRetry> _pendingRetries;
    QHash<QString, int> _retryFailures;
    WorkspaceLayout _layout;
    QHash<QString, Account*> _byId;
    QHash<QString, QPointer<Account>> _pendingNewServers;
    QSet<QString> _failedNewServers;
    AccountListModel _listModel;
    WorkspaceTreeModel _treeModel;
    QHash<QString, ViewNavigationSession*> _viewSessions;
    QString _selectedId;
    QHash<QString, QString> _lastSelectedByView;
    QHash<QString, RetirementPhase> _retirements;
    QSet<QString> _suspendingProfileAccounts;
    QSet<QString> _manuallyDisconnected;
    bool _invalidCatalog = false;
};

} // namespace Mattermost
