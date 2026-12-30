#include "AccountManager.h"

#include <QLoggingCategory>
#include <QTimer>
#include <QUrl>
#include <QUuid>

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
#include <QNetworkInformation>
#elif QT_VERSION < QT_VERSION_CHECK(6, 0, 0) && !defined(QT_NO_BEARERMANAGEMENT) && !defined(Q_OS_LINUX)
#include <QNetworkConfigurationManager>
#endif
#include <utility>

#include "Account.h"
#include "backend/AccountIdentity.h"
#include "backend/Backend.h"
#include "backend/SessionTokenStore.h"
#include "backend/DraftStore.h"
#include "backend/PostCacheService.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendUser.h"
#include "navigation/ViewNavigationSession.h"
#include "options/MLOptions.h"

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(accountRestoreLog, "mattermost.account.restore")
}

AccountManager::AccountManager(QObject* parent)
    : QObject(parent)
    , _treeModel(_layout, _listModel, this)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    if (QNetworkInformation::instance() || QNetworkInformation::loadDefaultBackend()) {
        if (auto* info = QNetworkInformation::instance()) {
            connect(info, &QNetworkInformation::reachabilityChanged,
                    this, [this] { onNetworkChanged(); });
            connect(info, &QNetworkInformation::transportMediumChanged,
                    this, [this] { onNetworkChanged(); });
        }
    }
#elif QT_VERSION < QT_VERSION_CHECK(6, 0, 0) && !defined(QT_NO_BEARERMANAGEMENT) && !defined(Q_OS_LINUX)
    auto* network = new QNetworkConfigurationManager(this);
    connect(network, &QNetworkConfigurationManager::onlineStateChanged,
            this, [this](bool) { onNetworkChanged(); });
    connect(network, &QNetworkConfigurationManager::configurationChanged,
            this, [this](const QNetworkConfiguration&) { onNetworkChanged(); });
#endif
}

AccountManager::~AccountManager()
{
    // QObject would otherwise delete children after our members (including
    // the catalog and view sessions' registry) have been destroyed.
    // Include discarded provisional accounts awaiting deleteLater.
    const auto accounts = findChildren<Account*>(QString(), Qt::FindDirectChildrenOnly);
    for (auto* item : accounts) {
        disconnect(item, nullptr, this, nullptr);
        _byId.remove(item->id());
        delete item;
    }
}

void AccountManager::onNetworkChanged()
{
    for (Account* item : allAccounts())
        item->onNetworkChanged();
}

void AccountManager::reloadSessionAfterReplayGap(const QString& id)
{
    Account* item = account(id);
    if (!item || !item->backend() || _retirements.contains(id))
        return;
    Backend* backend = item->backend();
    qCWarning(accountRestoreLog) << "Protocol recovery failed; retiring session" << id;
    item->cancelRetry();
    _suspendingProfileAccounts.insert(id);
    _retirements.insert(id, RetirementPhase::Preparing);
    item->setState(AccountConnectionState::Disconnected);
    backend->prepareForLogout();
    // Keep keychain token; release presentation before destroying Storage.
    requestSuspensionAcknowledgement(item, backend);
}

bool AccountManager::load(const QByteArray& json, QString* error)
{
    // Do not overwrite live account/session objects with a new layout.
    if (!_byId.isEmpty())
        return false;

    WorkspaceLayout parsed;
    if (!json.isEmpty()) {
        const auto restored = WorkspaceLayout::fromJson(json, error);
        if (!restored)
            return false;
        parsed = *restored;
    }
    _layout = std::move(parsed);
    for (const auto& record : _layout.accounts) {
        auto* item = ensureAccount(record.id);
        if (record.isConfigured() && !record.hasConnectionIdentity())
            item->_state = AccountConnectionState::AuthenticationRequired;
    }

    for (const auto& view : _layout.views) {
        if (view.id == _layout.activeViewId && !view.accountIds.isEmpty()) {
            _selectedId = view.accountIds.first();
            break;
        }
    }
    rebuildModel();
    _treeModel.refreshTopology();
    ensureViewSessions();
    qCInfo(accountRestoreLog) << "Account catalog loaded:"
                              << _layout.accounts.size() << "accounts,"
                              << _layout.profiles.size() << "profiles,"
                              << _layout.views.size() << "views";
    if (error)
        error->clear();
    return true;
}

bool AccountManager::loadFromOptions(QString* error)
{
    const QByteArray json = MLOptions::instance()->value<QByteArray>(
        QStringLiteral("workspaces/layout"));
    if (!load(json, error)) {
        qCWarning(accountRestoreLog) << "Saved account catalog is invalid";
        _invalidCatalog = true;
        return false;
    }
    return true;
}

void AccountManager::persist() const
{
    if (_invalidCatalog)
        return;
    const QByteArray json = _layout.accounts.isEmpty() ? QByteArray() : _layout.toJson();
    if (_layout.accounts.isEmpty() || !json.isEmpty())
        MLOptions::instance()->setValue<QByteArray>(
            QStringLiteral("workspaces/layout"), json);
}

bool AccountManager::sidebarBranchCollapsed(const QString& key, bool fallback) const
{
    for (const auto& view : _layout.views)
        if (view.id == _layout.activeViewId)
            return view.sidebarCollapsed.value(key).toBool(fallback);
    return fallback;
}

void AccountManager::setSidebarBranchCollapsed(const QString& key, bool collapsed)
{
    if (key.isEmpty())
        return;
    for (auto& view : _layout.views) {
        if (view.id != _layout.activeViewId)
            continue;
        if (view.sidebarCollapsed.value(key) != QJsonValue(collapsed)) {
            view.sidebarCollapsed.insert(key, collapsed);
            persist(); // A presentation change is not a workspace topology edit.
        }
        return;
    }
}

bool AccountManager::applyLayoutEdits(const WorkspaceLayout& proposed,
                                      QString* error)
{
    auto reject = [error](const QString& reason) {
        if (error) *error = reason;
        return false;
    };
    if (_invalidCatalog || _layout.accounts.isEmpty())
        return reject(QStringLiteral("Workspace catalog is unavailable"));
    if (!proposed.validate(error)) return false;
    if (proposed.accounts.size() != _layout.accounts.size())
        return reject(QStringLiteral("Adding or removing authenticated accounts requires the account lifecycle API"));
    // Never change a verified remote identity from a layout editor. Tokens
    // remain in the keyring; a different server/login must be added or
    // authenticated explicitly through the credential workflow.
    for (const auto& oldAccount : _layout.accounts) {
        const auto* updated = proposed.account(oldAccount.id);
        if (!updated || updated->serverBaseUrl != oldAccount.serverBaseUrl
            || updated->serverUserId != oldAccount.serverUserId
            || updated->loginName != oldAccount.loginName)
            return reject(QStringLiteral("Server identity cannot be edited without authentication"));
    }
    // Topology editors may have been opened before a branch was toggled.
    // Preserve current local presentation state for every surviving view.
    auto updated = proposed;
    for (auto& account : updated.accounts) {
        if (const auto* previous = _layout.account(account.id)) {
            const auto name = account.name;
            account = *previous;
            account.name = name;
        }
    }
    for (auto& view : updated.views)
        for (const auto& previous : _layout.views)
            if (view.id == previous.id) {
                view.sidebarCollapsed = previous.sidebarCollapsed;
                break;
            }
    commitLayout(std::move(updated));
    if (error) error->clear();
    return true;
}

void AccountManager::commitLayout(WorkspaceLayout updated)
{
    const QString oldViewId = _layout.activeViewId;
    const QString oldSelectedId = _selectedId;
    const QStringList oldProfileAccounts = _layout.activeProfileAccountIds();
    const QSet<QString> oldProfileIds(oldProfileAccounts.cbegin(),
                                     oldProfileAccounts.cend());
    _layout = std::move(updated);
    QStringList activeIds;
    for (const auto& view : _layout.views)
        if (view.id == _layout.activeViewId) {
            activeIds = view.accountIds;
            break;
        }
    if (!activeIds.contains(_selectedId))
        _selectedId = activeIds.value(0);
    if (!_selectedId.isEmpty())
        _lastSelectedByView.insert(_layout.activeViewId, _selectedId);
    for (auto it = _lastSelectedByView.begin(); it != _lastSelectedByView.end();) {
        bool found = false;
        for (const auto& view : _layout.views)
            if (view.id == it.key()) { found = true; break; }
        if (found) ++it;
        else it = _lastSelectedByView.erase(it);
    }
    for (auto it = _viewSessions.begin(); it != _viewSessions.end();) {
        bool found = false;
        for (const auto& view : _layout.views)
            if (view.id == it.key()) { found = true; break; }
        if (found) ++it;
        else {
            MLOptions::instance()->setValue<QByteArray>(QStringLiteral("navigation/views/") + it.key(), {});
            it.value()->deleteLater();
            it = _viewSessions.erase(it);
        }
    }
    ensureViewSessions();
    rebuildModel();
    _treeModel.refreshTopology();
    persist();
    emit layoutChanged();
    if (oldViewId != _layout.activeViewId) {
        emit activeViewChanged(_layout.activeViewId);
        emit activeViewSessionChanged();
    }
    if (oldSelectedId != _selectedId)
        emit activeBackendChanged(activeBackend());
    const QStringList nextProfileAccounts = _layout.activeProfileAccountIds();
    const QSet<QString> newProfileIds(nextProfileAccounts.cbegin(),
                                     nextProfileAccounts.cend());
    if (oldProfileIds != newProfileIds) {
        qCInfo(accountRestoreLog) << "PROFILE_MEMBERSHIP_EDIT" << oldProfileAccounts
            << "->" << nextProfileAccounts;
        reconcileActiveProfile();
    }
}

Account* AccountManager::ensureAccount(const QString& id)
{
    if (Account* existing = account(id))
        return existing;
    auto* added = new Account(id, *this);
    _byId.insert(id, added);
    connect(added, &Account::stateChanged, this,
            [this] { rebuildModel(); });
    return added;
}

ViewNavigationSession* AccountManager::viewSession(const QString& viewId) const
{
    return _viewSessions.value(viewId, nullptr);
}

bool AccountManager::hasOpenThreadTab(const QString& accountId, const QString& channelId,
                                     const QString& rootId) const
{
    if (accountId.isEmpty() || channelId.isEmpty() || rootId.isEmpty()) return false;
    QString profileId;
    for (const auto& view : _layout.views) {
        if (view.id == _layout.activeViewId) {
            profileId = view.profileId;
            break;
        }
    }
    if (profileId.isEmpty()) return false;
    for (const auto& view : _layout.views) {
        if (view.profileId != profileId || !view.accountIds.contains(accountId)) continue;
        const auto* session = viewSession(view.id);
        if (!session) continue;
        const auto& tabs = session->tabs();
        const auto* tab = tabs.at(tabs.findDestination(channelId, rootId, accountId));
        if (tab) return true;
    }
    return false;
}

QAbstractItemModel* AccountManager::activeViewTabs() const
{
    return viewSession(_layout.activeViewId);
}

void AccountManager::ensureViewSessions()
{
    for (const auto& view : _layout.views) {
        if (!_viewSessions.contains(view.id)) {
            auto* session = new ViewNavigationSession(view.id, this);
            session->setAllowedAccounts(view.accountIds);
            // A View is restored before any Backend connects. Only semantic
            // destinations and bookmarks are materialized at this stage.
            const QByteArray stored = MLOptions::instance()->value<QByteArray>(
                QStringLiteral("navigation/views/") + view.id);
            if (!stored.isEmpty() && !session->restoreSerializedSnapshot(stored))
                qCWarning(accountRestoreLog) << "Invalid navigation snapshot for view" << view.id;
            _viewSessions.insert(view.id, session);
        } else {
            // Retire destinations that no longer belong to this View without
            // resetting its model or allocating a second presenter.
            _viewSessions.value(view.id)->setAllowedAccounts(view.accountIds);
        }
    }
}

void AccountManager::persistViewSessions() const
{
    if (_invalidCatalog) return;
    auto* options = MLOptions::instance();
    for (const auto& view : _layout.views) {
        const auto* session = _viewSessions.value(view.id, nullptr);
        if (!session) continue;
        options->setValue<QByteArray>(
            QStringLiteral("navigation/views/") + view.id,
            session->serializeSnapshot());
    }
}

QVector<Account*> AccountManager::allAccounts() const
{
    QVector<Account*> result;
    result.reserve(_layout.accounts.size());
    for (const auto& record : _layout.accounts)
        if (Account* ptr = account(record.id))
            result.append(ptr);
    return result;
}

QVector<Backend*> AccountManager::registeredBackends() const
{
    QVector<Backend*> result;
    for (Account* item : allAccounts())
        if (item->backend() && item->backend()->loggedIn()
            && item->state() == AccountConnectionState::Connected)
            result.append(item->backend());
    return result;
}

Backend* AccountManager::activeBackend() const
{
    Account* item = account(_selectedId);
    return item && item->state() == AccountConnectionState::Connected
        && item->backend() && item->backend()->loggedIn()
        ? item->backend() : nullptr;
}

bool AccountManager::selectAccount(const QString& id)
{
    if (!account(id))
        return false;
    // Keep the existing preference rule: first look in the current view,
    // then in another view of this profile, then in another profile.
    WorkspaceLayout requested = _layout;
    if (!requested.selectAccount(id))
        return false;
    return applySelection(requested.activeViewId, id);
}

bool AccountManager::activateView(const QString& viewId, const QString& accountId)
{
    return applySelection(viewId, accountId);
}

bool AccountManager::applySelection(const QString& viewId, const QString& requestedId)
{
    const auto transition = _layout.transitionTo(viewId);
    if (!transition || transition->visibleAccountIds.isEmpty()
        || (!requestedId.isEmpty() && !transition->visibleAccountIds.contains(requestedId)))
        return false;

    const bool viewChanged = _layout.activeViewId != viewId;
    QString oldProfileId;
    if (viewChanged) {
        for (const auto& view : _layout.views) {
            if (view.id == _layout.activeViewId) {
                oldProfileId = view.profileId;
                break;
            }
        }
    }
    const bool profileChanged = viewChanged
        && oldProfileId != transition->targetProfileId;

    QString selected = requestedId;
    if (selected.isEmpty()) {
        const QString previous = _lastSelectedByView.value(viewId);
        if (!previous.isEmpty() && transition->visibleAccountIds.contains(previous))
            selected = previous;
        else if (transition->visibleAccountIds.contains(_selectedId))
            selected = _selectedId;
        else
            selected = transition->visibleAccountIds.first();
    }

    if (!viewChanged && _selectedId == selected)
        return true; // No UI, HTTP or model churn on repeated selection.

    if (viewChanged && !_selectedId.isEmpty())
        _lastSelectedByView.insert(_layout.activeViewId, _selectedId);
    if (viewChanged && !_layout.selectView(viewId))
        return false;
    const bool accountChanged = _selectedId != selected;
    _selectedId = selected;
    _lastSelectedByView.insert(viewId, selected);
    _treeModel.syncActiveView();
    rebuildModel();
    // Only the active *view* is persisted. Remembering a different account
    // inside the same view is process-local and requires no settings I/O.
    if (viewChanged)
        persist();

    if (viewChanged) {
        emit activeViewChanged(viewId);
        emit activeViewSessionChanged();
    }
    if (accountChanged)
        emit activeBackendChanged(activeBackend());

    if (profileChanged) {
        qCInfo(accountRestoreLog) << "PROFILE_SWITCH" << oldProfileId
            << "->" << transition->targetProfileId << "view=" << viewId;
        reconcileActiveProfile();
    }
    return true;
}

void AccountManager::restoreActiveProfile()
{
    qCInfo(accountRestoreLog) << "Restoring active profile";
    reconcileActiveProfile();
}

void AccountManager::reconcileActiveProfile()
{
    const QStringList admittedIds = _layout.activeProfileAccountIds();
    const QSet<QString> admitted(admittedIds.cbegin(), admittedIds.cend());
    // An unavailable account outside the new profile must not keep retrying.
    // Reset its state so a later profile activation can restore it afresh.
    for (Account* item : allAccounts()) {
        if (admitted.contains(item->id())) continue;
        item->cancelRetry();
        if (!item->backend() && !item->pendingBackend() && item->record()->hasConnectionIdentity()
            && item->state() == AccountConnectionState::Unavailable)
            item->setState(AccountConnectionState::Disconnected);
    }
    qCInfo(accountRestoreLog) << "Reconciling profile:"
                              << admittedIds.size() << "admitted accounts"
                              << "view=" << _layout.activeViewId << "accounts=" << admittedIds;

    // First mark EVERY outgoing connection for suspension, before emitting
    // any signals: the presentation may synchronously acknowledge one of
    // them. Otherwise a nested reconcile could start incoming accounts while
    // a second outgoing Backend is still alive.
    QVector<QPair<Account*, Backend*>> outgoing;
    const auto accounts = allAccounts();
    for (Account* item : accounts) {
        if (admitted.contains(item->id()))
            continue;
        if (Backend* backend = item->backend()) {
            if (_suspendingProfileAccounts.contains(item->id()))
                continue;
            _suspendingProfileAccounts.insert(item->id());
            // An explicit logout already owns retirement of this Backend.
            // Fence the profile transition, but do not prepare/reset twice.
            if (_retirements.contains(item->id()))
                continue;
            _retirements.insert(item->id(), RetirementPhase::Preparing);
            outgoing.append({item, backend});
        }
    }

    // setState(), cancelPending() and prepareForLogout() can notify other
    // objects synchronously. Every outgoing Backend is already fenced by
    // _suspendingProfileAccounts before any of those callbacks are delivered.
    for (Account* item : accounts) {
        // Connecting includes a queued intent that has no Backend yet.
        if (!admitted.contains(item->id()) && item->loginInProgress()) {
            qCInfo(accountRestoreLog) << "PROFILE_CANCEL_RESTORE" << item->id();
            item->cancelPending(AccountConnectionState::Disconnected);
        }
    }
    for (const auto& entry : outgoing) {
        qCInfo(accountRestoreLog) << "PROFILE_SUSPEND" << entry.first->id();
        entry.first->setState(AccountConnectionState::Disconnected);
        entry.second->prepareForLogout();
    }
    for (const auto& entry : outgoing)
        requestSuspensionAcknowledgement(entry.first, entry.second);

    // A profile is exclusive. Its new sessions may start only AFTER the
    // outgoing backend-dependent Widgets have been destroyed and acknowledged.
    if (!_suspendingProfileAccounts.isEmpty()) {
        qCInfo(accountRestoreLog) << "PROFILE_WAIT_RETIREMENT" << _suspendingProfileAccounts;
        return;
    }

    for (const QString& id : admittedIds) {
        Account* item = account(id);
        if (item && !item->_manuallyDisconnected && item->record()->hasConnectionIdentity()
            && item->state() == AccountConnectionState::Disconnected
            && !item->backend() && !item->pendingBackend())
            restoreAccount(id);
        else if (item)
            qCInfo(accountRestoreLog) << "PROFILE_RESTORE_SKIP" << id
                << "state=" << static_cast<int>(item->state())
                << "manualPause=" << item->_manuallyDisconnected
                << "backend=" << bool(item->backend())
                << "pending=" << bool(item->pendingBackend());
        else
            qCInfo(accountRestoreLog) << "PROFILE_RESTORE_SKIP" << id << "missing-account";
    }
}

bool AccountManager::isRetiring(const Backend* backend) const
{
    const Account* item = accountForBackend(backend);
    return item && item->backend() == backend && _retirements.contains(item->id());
}

bool AccountManager::retainsAccountData(const Account& account) const
{
    const auto it = _retirements.constFind(account.id());
    return it != _retirements.cend() && it.value() == RetirementPhase::Suspension;
}

bool AccountManager::registerRetirementParticipant(QObject& participant)
{
    if (_retirementParticipant || hasRetiringSessions() || participant.thread() != thread())
        return false;
    _retirementParticipant = &participant;
    connect(&participant, &QObject::destroyed, this, [this] {
        // A participant owns its views and must release them before it dies.
        // Resume pending work on the manager's event loop, not its destructor stack.
        for (const QString& id : _retirements.keys()) {
            auto* item = account(id);
            if (item && item->backend())
                queueUnclaimedRetirement(item, item->backend());
        }
    });
    return true;
}

void AccountManager::queueUnclaimedRetirement(Account* item, Backend* backend)
{
    const QPointer<Account> owner(item);
    const QPointer<Backend> session(backend);
    QMetaObject::invokeMethod(this, [this, owner, session] {
        if (!_retirementParticipant && owner && session)
            finishSessionRetirement(owner.data(), session.data());
    }, Qt::QueuedConnection);
}

void AccountManager::notifySessionRetirement(Account* item, Backend* backend)
{
    const QPointer<Account> owner(item);
    const QPointer<Backend> session(backend);
    emit sessionRetirementRequested(item, backend);
    if (!_retirementParticipant && owner && session)
        queueUnclaimedRetirement(owner.data(), session.data());
}

bool AccountManager::requestLogout(Backend& backend, bool authenticationExpired)
{
    Account* item = accountForBackend(&backend);
    if (!item || item->backend() != &backend || _retirements.contains(item->id()))
        return false;
    qCInfo(accountRestoreLog) << "ACCOUNT_LOGOUT" << item->id()
        << "authenticationExpired=" << authenticationExpired;
    _retirements.insert(item->id(), RetirementPhase::Preparing);
    prepareStop(item, authenticationExpired);
    _retirements.insert(item->id(), authenticationExpired
        ? RetirementPhase::Expired : RetirementPhase::Logout);
    notifySessionRetirement(item, &backend);
    return true;
}

void AccountManager::requestSuspensionAcknowledgement(Account* item, Backend* backend)
{
    _retirements.insert(item->id(), RetirementPhase::Suspension);
    notifySessionRetirement(item, backend);
}

void AccountManager::finishSessionRetirement(Account* item, Backend* backend)
{
    if (!item || !backend || item->backend() != backend)
        return;
    auto retirement = _retirements.find(item->id());
    if (retirement == _retirements.end()
        || retirement.value() == RetirementPhase::Preparing
        || retirement.value() == RetirementPhase::Finishing)
        return;
    const auto phase = retirement.value();
    retirement.value() = RetirementPhase::Finishing;
    // A suspension preserves account services and their pending demand.
    // Logout/expiry discard that demand before clearing the data store.
    if (phase == RetirementPhase::Suspension)
        finishProfileSuspension(item, backend);
    else {
        item->clearSessionServices();
        finishStop(item, phase == RetirementPhase::Expired);
    }
}

void AccountManager::finishProfileSuspension(Account* item, Backend* backend)
{
    if (!item || !backend || !_suspendingProfileAccounts.contains(item->id())
        || item->backend() != backend)
        return;

    qCInfo(accountRestoreLog) << "PROFILE_SUSPENSION_FINISH" << item->id();
    // The presentation has released its remaining transport-dependent views.
    // Retire only the network session; Account keeps the last authenticated data.
    item->cancelRetry();
    item->suspendBackend();
    emit accountUnregistered(backend);
    item->releaseBackend();
    ensureViewSessions();
    _retirements.remove(item->id());
    _suspendingProfileAccounts.remove(item->id());
    rebuildModel();
    reconcileActiveProfile();
}

Account* AccountManager::accountForBackend(const Backend* backend) const
{
    if (!backend)
        return nullptr;
    for (Account* item : allAccounts()) {
        if (item->backend() == backend || item->pendingBackend() == backend)
            return item;
    }
    return nullptr;
}

Account* AccountManager::findIdentity(const QString& server, const QString& userId) const
{
    const QString key = accountIdentityKey(server, userId);
    if (key.isEmpty())
        return nullptr;
    for (Account* item : allAccounts()) {
        const auto* record = item->record();
        if (record && record->hasConnectionIdentity()
            && key == accountIdentityKey(record->serverBaseUrl, record->serverUserId))
            return item;
    }
    return nullptr;
}

Backend* AccountManager::findAccount(const QString& server, const QString& userId) const
{
    const auto* item = findIdentity(server, userId);
    return item && item->backend() && item->backend()->loggedIn() ? item->backend() : nullptr;
}

Account* AccountManager::createAccount()
{
    return ensureAccount(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

void AccountManager::discardUnconfiguredAccount(Account* item)
{
    if (!item || account(item->id()) != item || item->record() || item->backend())
        return;
    _byId.remove(item->id());
    item->cancelPending(AccountConnectionState::Disconnected);
    item->deleteLater();
}

void AccountManager::forgetToken(Account* item, bool legacyOnly)
{
    for (auto& record : _layout.accounts) {
        if (record.id != item->id()) continue;
        if (legacyOnly && record.tokenGeneration != 0) return;
        const auto keys = SessionTokenStore::keysFor(record);
        record.tokenGeneration = legacyOnly ? 1 : record.nextTokenGeneration();
        persist();
        SessionTokenStore::remove(keys.mid(legacyOnly ? 1 : 0));
        return;
    }
}

bool AccountManager::forgetIdentity(Account* item)
{
    const auto* record = item->record();
    if (!record) return false;
    const auto server = record->serverBaseUrl;
    const auto userId = record->serverUserId;
    const auto keys = SessionTokenStore::keysFor(*record);
    // Suspension retains account data. Rebinding or removal must release
    // destinations and services before destroying their users and channels.
    _retirements.insert(item->id(), RetirementPhase::Finishing);
    for (const auto& view : _layout.views) {
        auto members = view.accountIds;
        if (members.removeAll(item->id()))
            viewSession(view.id)->setAllowedAccounts(members);
    }
    item->clearSessionServices(); // Can flush a pending post or a draft.
    if (!DraftStore::removeAccountFiles(item->id(), server, userId)) {
        _retirements.remove(item->id());
        ensureViewSessions();
        return false;
    }
    persistViewSessions();
    SessionTokenStore::remove(keys);
    item->forgetLocalSession();
    item->clearSidebarCache();
    PostCacheService::forgetAccount(item->_posts ? &item->_posts->cacheService() : nullptr,
                                    item->id(), server, userId);
    item->storage()->reset();
    _retirements.remove(item->id());
    return true;
}

bool AccountManager::removeAccount(const QString& id)
{
    auto* item = beginAccountEdit(id);
    if (_invalidCatalog || !item || item->_session)
        return false;
    auto updated = _layout;
    if (!updated.removeAccount(id))
        return false;
    // Removing the last profile can create a view for a previously unassigned
    // account. Making it selectable is not an instruction to connect it.
    if (!updated.activeViewId.isEmpty() && !viewSession(updated.activeViewId)) {
        for (const auto& member : updated.activeProfileAccountIds())
            account(member)->_manuallyDisconnected = true;
    }
    item->cancelRetry();
    if (!forgetIdentity(item)) return false;
    _byId.remove(id);
    item->deleteLater();
    commitLayout(std::move(updated));
    return true;
}

Account* AccountManager::beginAccountEdit(const QString& accountId)
{
    auto* item = account(accountId);
    if (!item || !item->record() || _retirements.contains(accountId))
        return nullptr;
    return item;
}

bool AccountManager::saveServerSettings(const QString& accountId, const QString& displayName,
                                        const QStringList& mirrors)
{
    if (_invalidCatalog)
        return false;
    for (auto& record : _layout.accounts) {
        if (record.id != accountId)
            continue;
        if (!displayName.isEmpty())
            record.name = displayName;
        record.mirrors = mirrors;
        persist();
        rebuildModel();
        _treeModel.refreshTopology();
        emit layoutChanged();
        return true;
    }
    return false;
}

void AccountManager::beginNewServerLogin(const BackendLoginData& credentials,
                                         const QString& displayName, const QStringList& mirrors)
{
    if (_invalidCatalog || Account::validateCredentials(credentials) != Account::CredentialError::None)
        return;
    auto* item = createAccount();
    item->login(credentials, displayName, [this, item](bool accepted, const QString&) {
        if (accepted)
            selectAccount(item->id());
        else if (!item->record())
            discardUnconfiguredAccount(item);
    }, Account::TokenPersistence::BestEffort, mirrors);
}

bool AccountManager::confirmIdentity(Account* item, const QString& server,
                                      const QString& userId, const QString& loginName,
                                      const QString& displayName)
{
    if (!item || account(item->id()) != item)
        return false;
    const QString key = accountIdentityKey(server, userId);
    if (key.isEmpty())
        return false;
    const auto* duplicate = findIdentity(server, userId);
    if (duplicate && duplicate != item)
        return false;
    WorkspaceLayout updated = _layout;
    const auto* previous = item->record();
    if (previous && !previous->hasConnectionIdentity()) {
        if (!updated.resolveUnconfiguredAccount(item->id(), server, userId, loginName))
            return false;
    } else if (previous && accountIdentityKey(previous->serverBaseUrl, previous->serverUserId) != key) {
        return false;
    } else if (updated.upsertAuthenticatedAccount(server, userId, loginName, displayName,
                                                   item->id()) != item->id()) {
        return false;
    }
    const bool verified = previous && previous->hasConnectionIdentity();
    if (!DraftStore::prepareAccountFiles(item->id(), verified ? previous->serverBaseUrl : server,
                                         userId, verified))
        return false;
    for (auto& record : updated.accounts)
        if (record.id == item->id()) {
            if (!displayName.isEmpty())
                record.name = displayName;
        }
    _layout = std::move(updated);
    return true;
}

void AccountManager::sessionStarted(Account* item, const QString& previousViewId)
{
    if (_selectedId.isEmpty())
        _selectedId = item->id();
    rebuildModel();
    _treeModel.refreshTopology();
    ensureViewSessions();
    persist();
    if (previousViewId != _layout.activeViewId) {
        emit activeViewChanged(_layout.activeViewId);
        emit activeViewSessionChanged();
    }
    auto* session = item->backend();
    if (_selectedId == item->id())
        emit activeBackendChanged(session);
    emit accountRegistered(session);
    emit accountConnected(item, session);
}

void AccountManager::rebuildModel()
{
    QVector<AccountListModel::Entry> entries;
    entries.reserve(_layout.accounts.size());
    for (const auto& record : _layout.accounts) {
        const Account* item = account(record.id);
        AccountConnectionState state = item
            ? item->state() : AccountConnectionState::Disconnected;
        if (!record.isConfigured())
            state = AccountConnectionState::SetupRequired;
        const auto failure = item ? item->lastLoginFailure() : LoginFailure{};
        entries.append({record.id, record.name, QUrl(record.serverBaseUrl).host(), state,
                        item && item->backend() ? item->backend()->serverVersion() : QString(),
                        failure.summary, failure.details});
    }
    _listModel.setEntries(entries, _selectedId);
}

bool AccountManager::disconnectAccount(const QString& id)
{
    Account* item = account(id);
    if (!item || _retirements.contains(id))
        return false;
    Backend* backend = item->backend();
    if (!backend) {
        if (!item->loginInProgress()
            && item->state() != AccountConnectionState::Unavailable)
            return false;
        item->_manuallyDisconnected = true;
        item->cancelRetry();
        item->cancelPending(AccountConnectionState::Disconnected);
        return true;
    }
    if (item->state() != AccountConnectionState::Connected)
        return false;

    // Mark the account before stopping the transport: WebSocket callbacks
    // cannot schedule another retry while the Widgets are being retired.
    item->_manuallyDisconnected = true;
    item->cancelRetry();
    _suspendingProfileAccounts.insert(id);
    _retirements.insert(id, RetirementPhase::Preparing);
    item->setState(AccountConnectionState::Disconnected);
    backend->prepareForLogout();
    // The presentation acknowledges suspension, just as when switching
    // an exclusive profile. No logout or keychain erase.
    requestSuspensionAcknowledgement(item, backend);
    return true;
}

void AccountManager::restoreAccount(const QString& id)
{
    Account* item = account(id);
    const auto* record = item ? item->record() : nullptr;
    // A direct Retry action must not bypass exclusive profile policy.
    // The caller first activates a view admitting the requested account.
    if (_invalidCatalog || !record || !record->hasConnectionIdentity()
        || !_layout.activeProfileAccountIds().contains(id)
        || !_suspendingProfileAccounts.isEmpty()
        || item->backend() || item->pendingBackend()) {
        qCInfo(accountRestoreLog) << "RESTORE_REJECTED" << id
            << "invalidCatalog=" << _invalidCatalog
            << "hasIdentity=" << (record && record->hasConnectionIdentity())
            << "admitted=" << _layout.activeProfileAccountIds().contains(id)
            << "retirementPending=" << !_suspendingProfileAccounts.isEmpty()
            << "backend=" << bool(item && item->backend())
            << "pending=" << bool(item && item->pendingBackend());
        return;
    }

    item->_manuallyDisconnected = false; // Explicit Connect overrides pause.
    item->cancelRetry(false);
    item->restoreSavedSession();
}

void AccountManager::prepareStop(Account* item, bool authenticationExpired)
{
    if (!item || !item->backend())
        return;
    item->cancelRetry();
    item->clearSidebarCache();
    item->setState(authenticationExpired
        ? AccountConnectionState::AuthenticationRequired
        : AccountConnectionState::Disconnected);
    forgetToken(item);
    item->forgetLocalSession();
    item->backend()->prepareForLogout();
    if (_selectedId == item->id())
        emit activeBackendChanged(nullptr);
}

void AccountManager::finishBackendRemoval(Account* item, Backend* backend)
{
    if (!item || !backend || item->backend() != backend)
        return;
    emit accountUnregistered(backend);
    item->releaseBackend();
    _retirements.remove(item->id());
    ensureViewSessions();
    if (item->id() == _selectedId)
        emit activeBackendChanged(nullptr);
    rebuildModel();
    if (_suspendingProfileAccounts.remove(item->id()))
        reconcileActiveProfile();
}

void AccountManager::finishStop(Account* item, bool authenticationExpired)
{
    if (!item || !item->backend())
        return;
    QPointer<Account> guard(item);
    QPointer<Backend> backend(item->backend());
    if (authenticationExpired) {
        backend->reset();
        QTimer::singleShot(0, this, [this, guard, backend] {
            finishBackendRemoval(guard, backend);
        });
    } else {
        backend->logout([this, guard, backend] {
            QTimer::singleShot(0, this, [this, guard, backend] {
                finishBackendRemoval(guard, backend);
            });
        });
    }
}

} // namespace Mattermost
