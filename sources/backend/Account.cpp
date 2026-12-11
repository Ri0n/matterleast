#include "Account.h"

#include "AccountManager.h"
#include "backend/AccountIdentity.h"
#include "backend/Backend.h"
#include "backend/CustomEmojiService.h"
#include "backend/AttachmentService.h"
#include "backend/PostRepository.h"
#include "backend/FollowingModel.h"
#include "backend/ConversationsManager.h"
#include "backend/PendingPostService.h"
#include "backend/DraftService.h"
#include "backend/SessionTokenStore.h"
#include "navigation/AppNavigationService.h"
#include "chat-area/OutboxPostSource.h"
#include "chat-area/ThreadPostSource.h"
#include "backend/types/BackendChannel.h"
#include <QLoggingCategory>
#include <QUrl>
#include <utility>

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(accountRestoreLog, "mattermost.account.restore")
const char* stateName(AccountConnectionState state)
{
    switch (state) {
    case AccountConnectionState::Disconnected: return "Disconnected";
    case AccountConnectionState::Connecting: return "Connecting";
    case AccountConnectionState::Connected: return "Connected";
    case AccountConnectionState::Unavailable: return "Unavailable";
    case AccountConnectionState::AuthenticationRequired: return "AuthenticationRequired";
    case AccountConnectionState::SetupRequired: return "SetupRequired";
    }
    return "Unknown";
}
int retryDelayMs(int failures)
{
    if (failures == 1) return 1500;
    if (failures == 2) return 4000;
    return qMin(120000, 15000 * (1 << qBound(0, failures - 3, 3)));
}
}

Account::Account(const QString& id, AccountManager& manager)
    : QObject(&manager)
    , _accountId(id)
    , _manager(manager)
    , _storage(std::make_shared<Storage>())
{
    _retryTimer.setSingleShot(true);
    connect(&_retryTimer, &QTimer::timeout, this, &Account::retryNow);
}

Account::~Account()
{
    _retryTimer.stop();
    clearIdleThreadSources();
    // Destroy the owned Backend before retained services. Previously released
    // sessions are already inert and no longer children of this Account.
    if (auto* session = _session.data()) {
        disconnect(session, nullptr, this, nullptr);
        delete session;
    }
}

const WorkspaceLayout::Account* Account::record() const
{
    return _manager.layout().account(_accountId);
}

QVector<WorkspaceLayout::SavedSearch> Account::savedSearches() const
{
    const auto* config = record();
    return config ? config->savedSearches : QVector<WorkspaceLayout::SavedSearch>{};
}

bool Account::saveSearch(const QString& teamId, const QString& terms, const QString& name)
{
    if (!teamId.isEmpty()) {
        const auto* team = _storage->getTeamById(teamId);
        if (!team || team->delete_at)
            return false;
    }
    if (!_manager._layout.saveSearch(id(), teamId, terms, name))
        return false;
    _manager.persist();
    emit savedSearchesChanged();
    flushSavedSearches();
    return true;
}

bool Account::removeSavedSearch(const QString& searchId)
{
    if (!_manager._layout.removeSavedSearch(id(), searchId))
        return false;
    _manager.persist();
    emit savedSearchesChanged();
    flushSavedSearches();
    return true;
}

void Account::applySavedSearchPreferences(const QJsonArray& preferences, bool snapshot, bool deleted)
{
    if (_manager._layout.applySavedSearchPreferences(id(), preferences, snapshot, deleted)) {
        _manager.persist();
        emit savedSearchesChanged();
    }
    if (snapshot)
        flushSavedSearches();
}

void Account::flushSavedSearches()
{
    auto* session = backend();
    const auto* config = record();
    if (!session || !session->loggedIn() || session->networkSession().retired() || !config)
        return;
    const auto pending = config->pendingSavedSearches;
    for (auto it = pending.constBegin(); it != pending.constEnd(); ++it) {
        const auto key = it.key();
        if (_savedSearchWrites.contains(key))
            continue;
        // QJsonObject iterators can return a proxy (QJsonValueConstRef on
        // Qt 6). Capture an owning value, not a reference into this snapshot.
        const QJsonValue value = it.value();
        _savedSearchWrites.insert(key);
        const BackendUserPreferences preference{WorkspaceLayout::savedSearchCategory(), key, value.toString()};
        const auto done = [guard = QPointer<Account>(this), session, key, value](bool ok) {
            if (!guard || guard->backend() != session)
                return;
            guard->_savedSearchWrites.remove(key);
            const bool acknowledged = ok && guard->_manager._layout.acknowledgeSavedSearch(guard->id(), key, value);
            if (acknowledged)
                guard->_manager.persist();
            // A newer local edit may have superseded this request. Serialize
            // per key; do not spin on a failed unchanged write.
            const auto* current = guard->record();
            if (current && current->pendingSavedSearches.contains(key)
                && current->pendingSavedSearches.value(key) != value) {
                guard->flushSavedSearches();
            } else if (acknowledged) {
                // Reconcile after the write: a concurrent remote change may
                // have arrived while the optimistic overlay masked it.
                session->retrieveUserPreferences();
            }
        };
        if (value.isNull())
            session->deleteUserPreferences(preference, done);
        else
            session->updateUserPreferences(preference, done);
    }
}

PostRepository& Account::posts()
{
    if (!_posts)
        _posts = std::make_unique<PostRepository>(*_storage, nullptr, &conversations());
    return *_posts;
}

FollowingModel& Account::following()
{
    if (!_following)
        _following = std::make_unique<FollowingModel>(*_storage, conversations());
    return *_following;
}

ConversationsManager& Account::conversations()
{
    if (!_conversations)
        _conversations = std::make_unique<ConversationsManager>(*_storage);
    return *_conversations;
}

PendingPostService& Account::outbox()
{
    if (!_outbox) {
        _outbox = std::make_unique<PendingPostService>(*_storage, drafts());
        _outbox->setAttachmentService(attachments());
    }
    return *_outbox;
}

DraftService& Account::drafts()
{
    if (!_drafts)
        _drafts = std::make_unique<DraftService>(*_storage);
    return *_drafts;
}

AppNavigationService& Account::navigation()
{
    if (!_navigation)
        _navigation = std::make_unique<AppNavigationService>(*_storage, posts());
    return *_navigation;
}

AttachmentService& Account::attachments()
{
    if (!_attachments)
        _attachments = std::make_unique<AttachmentService>();
    return *_attachments;
}

AbstractPostSource* Account::createPostSource(BackendChannel& channel, const QString& rootId,
                                            QObject& owner)
{
    if (storage() != &channel.storage)
        return nullptr;
    if (!rootId.isEmpty()) {
        for (int i = static_cast<int>(_idleThreadSources.size()) - 1; i >= 0; --i) {
            const auto entry = _idleThreadSources.at(i);
            if (!entry.channel || !entry.source) {
                _idleThreadSources.removeAt(i);
                delete entry.source.data();
            } else if (entry.channel.data() == &channel && entry.rootId == rootId) {
                _idleThreadSources.removeAt(i);
                auto* source = entry.source.data();
                source->setParent(&owner);
                return source;
            }
        }
    }
    auto* source = OutboxPostSource::create(posts(), outbox(), channel, rootId, owner);
    source->authoritativeSource()->setRecoveryDemand(false);
    connect(this, &Account::typingReset, source->authoritativeSource(),
            &AbstractPostSource::clearTyping);
    if (!rootId.isEmpty()) {
        // An idle chain must not survive the canonical channel it references.
        // Live presentations have their own synchronous membership teardown.
        connect(&channel, &QObject::destroyed, source, [this, source] {
            if (source->parent() == this)
                delete source;
        });
    }
    return source;
}

void Account::retainThreadPostSource(BackendChannel& channel, AbstractPostSource& source)
{
    auto* thread = qobject_cast<ThreadPostSource*>(source.authoritativeSource());
    if (!thread || storage() != &channel.storage || !thread->prepareForReuse())
        return;
    // Never share an active source between frontends: their demand/seek
    // generations are independent. Only detached, quiescent sources enter LRU.
    thread->setTypingRequested(false);
    thread->setRecoveryDemand(false);
    const QString rootId = thread->rootPostId();
    for (int i = static_cast<int>(_idleThreadSources.size()) - 1; i >= 0; --i) {
        const auto entry = _idleThreadSources.at(i);
        if (!entry.channel || !entry.source
            || (entry.channel.data() == &channel && entry.rootId == rootId)) {
            _idleThreadSources.removeAt(i);
            delete entry.source.data();
        }
    }
    source.setParent(this);
    _idleThreadSources.append(IdleThreadSource{&channel, rootId, &source});
    constexpr int MaxIdleThreads = 16;
    while (_idleThreadSources.size() > MaxIdleThreads)
        delete _idleThreadSources.takeFirst().source.data();
}

void Account::clearIdleThreadSources()
{
    while (!_idleThreadSources.isEmpty())
        delete _idleThreadSources.takeFirst().source.data();
}

Backend* Account::backend() const
{
    return loginInProgress() ? nullptr : _session.data();
}

Backend* Account::pendingBackend() const
{
    return loginInProgress() ? _session.data() : nullptr;
}

void Account::setState(AccountConnectionState state)
{
    if (_state == state)
        return;
    qCInfo(accountRestoreLog) << "ACCOUNT_STATE" << id()
        << stateName(_state) << "->" << stateName(state)
        << "session=" << bool(_session) << "manualPause=" << _manuallyDisconnected;
    _state = state;
    emit stateChanged();
}

Backend* Account::createPendingBackend(const QString& explicitServer)
{
    if (_session)
        return nullptr;
    const auto* configuration = record();
    const QString expectedIdentity = configuration && configuration->hasConnectionIdentity()
        ? accountIdentityKey(explicitServer.isEmpty() ? configuration->serverBaseUrl : explicitServer,
                             configuration->serverUserId)
        : QString();
    const QPointer<Backend> created(new Backend(this, _storage, expectedIdentity));
    _session = created;
    setState(AccountConnectionState::Connecting);
    return pendingBackend() == created.data() ? created.data() : nullptr;
}

Account::CredentialError Account::validateCredentials(const BackendLoginData& credentials)
{
    const QUrl endpoint(credentials.domain);
    if (!endpoint.isValid() || endpoint.host().isEmpty() || !endpoint.userInfo().isEmpty()
        || endpoint.hasQuery() || endpoint.hasFragment()
        || (endpoint.scheme() != QLatin1String("https")
            && endpoint.scheme() != QLatin1String("http")))
        return CredentialError::InvalidServer;
    if (credentials.username.isEmpty()
        || (credentials.password.isEmpty() && credentials.token.isEmpty()))
        return CredentialError::MissingCredentials;
    return CredentialError::None;
}

void Account::cancelLogin()
{
    if (loginInProgress()) {
        qCInfo(accountRestoreLog) << "ACCOUNT_CANCEL_LOGIN" << id();
        cancelPending(AccountConnectionState::AuthenticationRequired);
    }
}

void Account::login(BackendLoginData credentials, QString displayName,
                    std::function<void(bool, QString)> done, TokenPersistence persistence,
                    bool allowServerChange)
{
    _lastLoginFailure = {};
    if (validateCredentials(credentials) != CredentialError::None) {
        _lastLoginFailure = {tr("Invalid server or credentials."), {}};
        if (done) done(false, {});
        return;
    }
    auto* session = createPendingBackend(allowServerChange ? credentials.domain : QString());
    if (!session) {
        if (done) done(false, {});
        return;
    }
    const QPointer<Account> guard(this);
    const QPointer<Backend> pending(session);
    connect(session, &Backend::onNetworkError, this,
            [this, session](uint32_t number, const QString& text) {
        if (pendingBackend() == session)
            emit loginNetworkError(number, text);
    });
    connect(session, &Backend::onHttpError, this,
            [this, session](uint32_t number, const QString& text) {
        if (pendingBackend() == session)
            emit loginHttpError(number, text);
    });
    session->login(credentials, [guard, pending, loginName = credentials.username,
                                 displayName, persistence, allowServerChange, done = std::move(done)](const QString& token) {
        if (!guard || !pending || guard->pendingBackend() != pending.data())
            return;
        if (token.isEmpty()) {
            guard->_lastLoginFailure = pending->lastLoginFailure();
            guard->cancelPending(pending->lastLoginFailureTransient()
                ? AccountConnectionState::Unavailable : AccountConnectionState::AuthenticationRequired);
            if (done) done(false, {});
            return;
        }
        const QString server = pending->networkSession().host();
        const auto* duplicate = guard->_manager.findIdentity(server, pending->getLoginUser().id);
        if (duplicate && duplicate != guard.data()) {
            const QString duplicateId = duplicate->id();
            guard->cancelPending(AccountConnectionState::AuthenticationRequired);
            if (done) done(false, duplicateId);
            return;
        }

        const auto complete = [guard, pending, loginName, displayName, persistence, allowServerChange, done](bool stored) {
            if (!guard || !pending || guard->pendingBackend() != pending.data())
                return;
            if (!stored) {
                guard->_lastLoginFailure = {tr("Secure credential storage failed."), {}};
                guard->cancelPending(AccountConnectionState::Unavailable);
                if (done) done(false, {});
                return;
            }
            const bool accepted = guard->finishLogin(loginName, displayName,
                persistence == TokenPersistence::BestEffort, allowServerChange);
            if (!accepted) {
                guard->_lastLoginFailure = {tr("Account identity could not be confirmed."), {}};
                guard->cancelPending(AccountConnectionState::AuthenticationRequired);
            }
            if (done) done(accepted, {});
        };
        if (persistence == TokenPersistence::Required) {
            // Import must not commit a catalog until the verified token is
            // durable. Keep the pending session fenced during the keyring write.
            SessionTokenStore::write(guard.data(), server, loginName, token, complete);
        } else {
            complete(true);
        }
    });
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
        session->restoreLogin(credentials, [guard, session](const QString& token) {
            if (!guard || !session || guard->pendingBackend() != session.data())
                return;
            if (token.isEmpty()) {
                qCWarning(accountRestoreLog)
                    << "Saved session verification did not succeed for account"
                    << guard->id();
                // The protocol client already handles transient network errors.
                guard->restoreFailed(false);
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
            if (!guard->finishLogin(configuration->loginName, configuration->name, false)) {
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
    qCInfo(accountRestoreLog) << "ACCOUNT_RESTORE_FAILED" << id()
        << "retryable=" << retryable;
    cancelPending(retryable ? AccountConnectionState::Unavailable
                            : AccountConnectionState::AuthenticationRequired);
    // State observers may have changed the profile synchronously.
    if (retryable && _manager.activeProfileAccountIds().contains(id())
        && _manager._suspendingProfileAccounts.isEmpty())
        scheduleRetry();
    else
        cancelRetry();
}

void Account::scheduleRetry()
{
    if (_manuallyDisconnected || _retryTimer.isActive())
        return;
    const int delay = retryDelayMs(++_retryFailures);
    qCInfo(accountRestoreLog) << "Credential-store retry" << id() << "in" << delay << "ms";
    _retryTimer.start(delay);
}

void Account::cancelRetry(bool resetFailures)
{
    _retryTimer.stop();
    if (resetFailures)
        _retryFailures = 0;
}

void Account::retryNow()
{
    _retryTimer.stop();
    if (_manager._invalidCatalog || _manuallyDisconnected
        || !_manager.activeProfileAccountIds().contains(id()))
        return;
    if (backend() || pendingBackend() || (state() != AccountConnectionState::Unavailable
                     && state() != AccountConnectionState::Disconnected))
        return;
    if (!_manager._suspendingProfileAccounts.isEmpty())
        scheduleRetry();
    else
        _manager.restoreAccount(id());
}

void Account::onNetworkChanged()
{
    if (auto* session = backend())
        session->onNetworkChanged();
    else if (auto* candidate = pendingBackend())
        candidate->onNetworkChanged();
    if (_retryTimer.isActive())
        retryNow();
}

void Account::bindSessionServices(Backend* session)
{
    // The owner binds retained application services to the verified session.
    // Backend only publishes protocol events; it never attaches these services.
    CustomEmojiService::instance(*session).setRegistry(&_emojiRegistry);
    posts().setBackend(session);
    navigation().setBackend(session);
    if (_storage->loginUser)
        attachments().setCacheScope(posts().cacheService(), _storage->serverEndpoint(),
                                    _storage->loginUser->id);
    attachments().setBackend(session);
    // Outbox startup may recover unsent messages into the draft store.
    drafts().setBackend(session);
    outbox().setBackend(session);
    conversations().setBackend(session);
    following().setBackend(session);
}

void Account::observeBackend(Backend* session)
{
    connect(session, &Backend::userPreferencesReceived, this, [this, session](const QJsonArray& preferences) {
        if (backend() == session)
            applySavedSearchPreferences(preferences, true);
    });
    connect(session, &Backend::userPreferencesChanged, this,
            [this, session](const QJsonArray& preferences, bool deleted) {
        if (backend() == session)
            applySavedSearchPreferences(preferences, false, deleted);
    });
    connect(session, &Backend::userTyping, this,
            [this, session](const QString& channelId, const QString& rootId,
                            const QString& userId, int lifetimeMs) {
        if (backend() != session)
            return;
        if (auto* channel = _storage->getChannelById(channelId))
            emit channel->typingObserved(rootId, userId, lifetimeMs);
    });
    connect(session, &Backend::typingUserResolved, this,
            [this, session](const QString& channelId, const QString& userId) {
        if (backend() != session)
            return;
        if (auto* channel = _storage->getChannelById(channelId))
            emit channel->typingProfileResolved(userId);
    });
    connect(session, &Backend::userPosted, this,
            [this, session](const QString& channelId, const QString& rootId,
                            const QString& userId) {
        if (backend() != session)
            return;
        if (auto* channel = _storage->getChannelById(channelId))
            emit channel->typingEnded(rootId, userId);
    });
    connect(session, &Backend::onWebSocketDisconnect, this, [this, session] {
        if (backend() == session)
            emit typingReset();
    });
    connect(session, &Backend::sessionEnding, this, [this, session] {
        if (backend() == session)
            emit typingReset();
    });
    connect(session, &Backend::authenticationExpired, this, [this, session] {
        if (backend() == session) {
            qCInfo(accountRestoreLog) << "ACCOUNT_AUTH_EXPIRED" << id();
            _manager.requestLogout(*session, true);
        }
    });
    connect(session, &Backend::serverVersionChanged, this, [this, session] {
        if (backend() == session)
            _manager.rebuildModel();
    });
    connect(session, &Backend::realtimeRecoveryFailed, this, [this, session] {
        if (backend() == session && _manager.activeProfileAccountIds().contains(id()))
            _manager.reloadSessionAfterReplayGap(id());
    });
}

void Account::cancelPending(AccountConnectionState nextState)
{
    qCInfo(accountRestoreLog) << "ACCOUNT_CANCEL_PENDING" << id()
        << "target=" << stateName(nextState) << "backend=" << bool(backend())
        << "pending=" << bool(pendingBackend());
    if (backend())
        return;
    if (pendingBackend())
        retireSession();
    setState(nextState);
}

bool Account::finishLogin(QString loginName, QString displayName, bool persistToken,
                          bool allowServerChange)
{
    auto* session = pendingBackend();
    if (!session || !session->loggedIn() || !session->getStorage().loginUser)
        return false;
    const QString server = session->networkSession().host();
    const QString userId = session->getLoginUser().id;
    const auto* previous = record();
    const QString previousServer = previous ? previous->serverBaseUrl : QString();
    const QString previousLogin = previous ? previous->loginName : QString();
    const QString previousViewId = _manager.layout().activeViewId;
    if (displayName.isEmpty())
        displayName = QUrl(server).host() + QStringLiteral(" — ") + session->getLoginUser().username;
    if (!_manager.confirmIdentity(this, server, userId, loginName, displayName, allowServerChange))
        return false;

    bindSessionServices(session);
    _manuallyDisconnected = false;
    cancelRetry();
    observeBackend(session);
    setState(AccountConnectionState::Connected);
    if (persistToken) {
        const QString token = session->networkSession().token();
        if (!token.isEmpty()) {
            SessionTokenStore::write(this, server, loginName, token,
                [guard = QPointer<Account>(this), previousServer, previousLogin, server, loginName]
                (bool success) {
                if (!success || !guard)
                    return;
                emit guard->_manager.credentialsStored(server, loginName);
                if (!previousLogin.isEmpty()
                    && SessionTokenStore::keyFor(previousServer, previousLogin)
                        != SessionTokenStore::keyFor(server, loginName))
                    SessionTokenStore::remove(guard.data(), previousServer, previousLogin);
            });
        }
    }
    if (backend() != session || session->networkSession().retired())
        return false;
    session->startAccountData();
    emit sessionChanged(session);
    _manager.sessionStarted(this, previousViewId);
    return true;
}

void Account::clearSessionServices()
{
    emit retainedDataClearing();
    clearIdleThreadSources();
    if (_attachments)
        _attachments->clearSessionState();
    _emojiRegistry.clearCustomEmojis();
    if (_navigation)
        _navigation->cancelPendingNavigation();
    if (_outbox)
        _outbox->clear();
    if (_drafts)
        _drafts->clear();
    if (_posts)
        _posts->clear();
    if (_following)
        _following->clear();
    if (_conversations)
        _conversations->clear();
}

void Account::suspendBackend()
{
    if (auto* session = backend())
        session->suspendSession();
}

void Account::releaseBackend()
{
    if (!backend())
        return;
    retireSession();
    emit sessionChanged(nullptr);
}

void Account::retireSession()
{
    auto* session = _session.data();
    Q_ASSERT(session);
    _session.clear();
    _savedSearchWrites.clear();
    emit typingReset();
    disconnect(session, nullptr, this, nullptr);
    disconnect(this, nullptr, session, nullptr);
    // End all protocol work and detach from shared Storage synchronously.
    // QObject destruction is only memory reclamation, not a connection gate.
    session->retire();
    session->setParent(nullptr);
    session->deleteLater();
}
} // namespace Mattermost
