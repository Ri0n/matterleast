#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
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
    bool hasOpenThreadTab(const QString& accountId, const QString& channelId,
                         const QString& rootId) const;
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
    bool activateView(const QString& viewId, const QString& accountId = {});
    QString activeViewId() const { return _layout.activeViewId; }
    void persist() const;
    bool sidebarBranchCollapsed(const QString& key, bool fallback) const;
    void setSidebarBranchCollapsed(const QString& key, bool collapsed);
    // Commit edited profile/view topology atomically. Connection identity and
    // credentials are immutable here; account labels may be changed. All
    // network lifetime reconciliation remains owned by AccountManager.
    bool applyLayoutEdits(const WorkspaceLayout& proposed, QString* error = nullptr);

    // Runtime registration is immediate; only verified configuration is persisted.
    Account* createAccount();
    void discardUnconfiguredAccount(Account* account);

    // Opening the editor is observational: preserve connection state and
    // any pending restoration until the user explicitly signs in.
    Account* beginAccountEdit(const QString& accountId);
    // Credential form closes before authentication; progress stays in the tree.
    void beginNewServerLogin(const BackendLoginData& credentials,
                             const QString& displayName = {}, const QStringList& mirrors = {});
    Backend* findAccount(const QString& server, const QString& userId) const;

    void restoreAccount(const QString& id);
    // Manual disconnect is transport/session suspension, not logout: leave
    // the keyring token untouched and skip automatic profile reconciliation.
    bool disconnectAccount(const QString& id);
    // Starts only accounts admitted by the active profile, including hidden
    // accounts in its other views. Unavailable sessions retry automatically
    // by their own Account; confirmed auth failures require user action.
    void restoreActiveProfile();
    // A platform connectivity/route change is a hint, not proof of reachability.
    // Broadcast on the account manager's thread; each Account handles it.
    void onNetworkChanged();

    // Register the one composition-root participant before starting sessions.
    // Signal observers alone do not defer retirement. The participant must
    // outlive all dependent views and acknowledge after releasing them.
    bool registerRetirementParticipant(QObject& participant);

    // Request retirement of a live session. A registered participant must
    // acknowledge after releasing dependent views; otherwise completion is queued.
    bool requestLogout(Backend& backend, bool authenticationExpired = false);
    bool isRetiring(const Backend* backend) const;
    bool retainsAccountData(const Account& account) const;
    bool hasRetiringSessions() const { return !_retirements.isEmpty(); }
    void finishSessionRetirement(Account* account, Backend* backend);

signals:
    void accountRegistered(Backend* backend);
    void accountUnregistered(Backend* backend);
    void activeBackendChanged(Backend* backend);
    void newServerLoginFailed(const QString& message);
    void accountConnected(Account* account, Backend* backend);
    void activeViewChanged(const QString& viewId);
    void activeViewSessionChanged();
    void layoutChanged();
    // Transport is stopped, but Storage remains intact until the frontend
    // acknowledges with finishSessionRetirement. Suspension keeps credentials.
    void sessionRetirementRequested(Account* account, Backend* backend);
    void tokenStorageFailed(Account* account, Backend* session);
    // Emitted only after a verified account's token is safely stored in
    // platform keychain. The migration layer may then drop old plaintext.
    void credentialsStored(const QString& server, const QString& loginName);

private:
    friend class Account;
    bool saveServerSettings(const QString& accountId, const QString& displayName,
                            const QStringList& mirrors);
    friend class AccountTestSession;
    Account* ensureAccount(const QString& id);
    Account* findIdentity(const QString& server, const QString& userId) const;
    bool confirmIdentity(Account* account, const QString& server, const QString& userId,
                         const QString& loginName, const QString& displayName,
                         bool allowServerChange, const std::optional<QStringList>& mirrors);
    void sessionStarted(Account* account, const QString& previousViewId);
    void rebuildModel();
    void finishBackendRemoval(Account* account, Backend* backend);
    void prepareStop(Account* account, bool authenticationExpired);
    void finishStop(Account* account, bool authenticationExpired);
    void finishProfileSuspension(Account* account, Backend* backend);
    enum class RetirementPhase { Preparing, Suspension, Logout, Expired, Finishing };
    void requestSuspensionAcknowledgement(Account* account, Backend* backend);
    void notifySessionRetirement(Account* account, Backend* backend);
    void queueUnclaimedRetirement(Account* account, Backend* backend);
    void reloadSessionAfterReplayGap(const QString& id);
    bool applySelection(const QString& viewId, const QString& accountId);
    void reconcileActiveProfile();
    void ensureViewSessions();
    QStringList activeProfileAccountIds() const { return _layout.activeProfileAccountIds(); }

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
    QPointer<QObject> _retirementParticipant;
    QSet<QString> _suspendingProfileAccounts;
    bool _invalidCatalog = false;
};

} // namespace Mattermost
