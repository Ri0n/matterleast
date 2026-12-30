#include "ConversationAliasService.h"
#include "ActiveDirectory.h"
#include "PluginCache.h"
#include "backend/types/BackendUser.h"
#include "Account.h"
#include "options/MLOptions.h"
#include "options/StorageProfile.h"

#include "AccountManager.h"
#include "backend/AccountIdentity.h"
#include "backend/Backend.h"
#include "backend/UserPreferencesSync.h"
#include "backend/CustomEmojiService.h"
#include "backend/AttachmentService.h"
#include "backend/PostRepository.h"
#include "backend/FollowingModel.h"
#include "backend/ConversationsManager.h"
#include "backend/PendingPostService.h"
#include "backend/PostProps.h"
#include "chat-area/QuotedReplyFormat.h"
#include "reactions/ReactionUsageTracker.h"
#include "backend/DraftService.h"
#include "backend/SessionTokenStore.h"
#include "backend/LocalMessageCrypto.h"
#include <QSysInfo>
#include "backend/UserProfileService.h"
#include "navigation/AppNavigationService.h"
#include "chat-area/OutboxPostSource.h"
#include "chat-area/ThreadPostSource.h"
#include "backend/types/BackendChannel.h"
#include <QLoggingCategory>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QJsonArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRunnable>
#include <QThreadPool>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <mutex>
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
constexpr qint64 MaxSidebarCacheBytes = 8 * 1024 * 1024;

QString defaultAccountName(const QString& server, const QString& user)
{
    return QUrl(server).host() + QStringLiteral(" — ") + user;
}

// A provisional label can contain an email or a differently cased login.
// Prefer the returned username once available, preserving any custom label.
QString savedAccountName(const WorkspaceLayout::Account* previous)
{
    if (!previous || (!previous->hasConnectionIdentity() && previous->hasPendingConfiguration()
        && previous->name == defaultAccountName(previous->connectionServer(), previous->connectionLogin())))
        return {};
    return previous->name;
}

QString sidebarCachePath(const QString& accountId)
{
    const auto root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (root.isEmpty())
        return {};
    const auto key = QCryptographicHash::hash(accountId.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(root).filePath(QStringLiteral("sidebar-accounts/") + QString::fromLatin1(key) + QStringLiteral(".json"));
}

// The machine ID is not secret. This opt-in envelope obscures the token
// and detects corruption, but cannot protect it from a local profile reader.
QString localTokenPath(const QString& id)
{
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (root.isEmpty() || id.isEmpty()) return {};
    const auto name = QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(root).filePath(QStringLiteral("sessions/") + QString::fromLatin1(name));
}

QByteArray localTokenKey(const WorkspaceLayout::Account& record)
{
    const auto machine = QSysInfo::machineUniqueId();
    const auto identity = accountIdentityKey(record.serverBaseUrl, record.serverUserId);
    if (machine.isEmpty() || identity.isEmpty()) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayLiteral("matterleast-local-session-v1"));
    const auto& profile = StorageProfile::current();
    if (profile.isolated()) hash.addData(profile.keychainService().toUtf8());
    for (const auto& part : {machine, record.id.toUtf8(), identity.toUtf8(), record.loginName.toUtf8()}) {
        hash.addData(QByteArray::number(part.size()) + ':' + part);
    }
    return hash.result();
}

constexpr int MaxLocalTokenBytes = 65536;

QString readLocalToken(const WorkspaceLayout::Account& record)
{
    QFile file(localTokenPath(record.id));
    if (file.fileName().isEmpty() || !file.open(QIODevice::ReadOnly)) return {};
    QByteArray clear;
    const auto data = file.read(MaxLocalTokenBytes + 1);
    if (data.size() > MaxLocalTokenBytes
        || !LocalMessageCrypto::decrypt(data, localTokenKey(record), record.id.toUtf8(), &clear))
        return {};
    return QString::fromUtf8(clear);
}

int retryDelayMs(int failures)
{
    if (failures == 1) return 1500;
    if (failures == 2) return 4000;
    return qMin(120000, 15000 * (1 << qBound(0, failures - 3, 3)));
}
}

// One serial queue per active account. Workers only see immutable JSON and
// paths. Draining the queue before removal fences late writes after logout.
struct Account::SidebarCache : QObject {
    explicit SidebarCache(const QString& accountId) : path(sidebarCachePath(accountId))
    {
        io.setMaxThreadCount(1);
        io.setExpiryTimeout(3000);
    }
    ~SidebarCache() { io.waitForDone(); }

    static QByteArray read(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > MaxSidebarCacheBytes)
            return {};
        const auto bytes = file.read(MaxSidebarCacheBytes + 1);
        return bytes.size() <= MaxSidebarCacheBytes ? bytes : QByteArray{};
    }

    void prefetch(std::function<void()> ready)
    {
        if (path.isEmpty())
            return;
        io.start(QRunnable::create([this, ready = std::move(ready)] {
            const auto bytes = read(path);
            if (bytes.isEmpty()) return;
            auto parsed = QJsonDocument::fromJson(bytes).object();
            digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
            std::lock_guard lock(seedMutex);
            if (seedConsumed)
                return;
            seed = std::move(parsed);
            // The cache owns the queued delivery, so invalidation cancels it.
            if (ready)
                QMetaObject::invokeMethod(this, ready, Qt::QueuedConnection);
        }));
    }

    QJsonObject takeSeed()
    {
        // The lock only protects the handoff. If authentication beats disk
        // I/O, continue with the live bootstrap and discard any late seed.
        std::lock_guard lock(seedMutex);
        seedConsumed = true;
        return std::exchange(seed, QJsonObject{});
    }

    void save(const QJsonObject& snapshot)
    {
        if (path.isEmpty())
            return;
        // Coalesce waiting snapshots even when the filesystem is slow.
        io.clear();
        io.start(QRunnable::create([this, snapshot] {
            auto bytes = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
            if (bytes.size() > MaxSidebarCacheBytes && snapshot.contains("extensions")) {
                auto core = snapshot;
                core.remove("extensions");
                bytes = QJsonDocument(core).toJson(QJsonDocument::Compact);
            }
            if (bytes.size() > MaxSidebarCacheBytes)
                return;
            const auto next = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
            if (digest == next || !QDir().mkpath(QFileInfo(path).absolutePath()))
                return;
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return;
            if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
                return;
            if (file.write(bytes) == bytes.size() && file.commit())
                digest = next;
        }));
    }

    const QString path;
    QByteArray digest;
    std::mutex seedMutex;
    bool seedConsumed = false;
    QJsonObject seed;
    QThreadPool io;
    QString scope;
    PluginCache plugins;
#ifdef MATTERLEAST_HAS_DIRECTORY
    QString directoryKey;
    QJsonObject directorySeed;
#endif
    bool captured = false; // Account thread only.
};

Account::Account(const QString& id, AccountManager& manager)
    : QObject(&manager)
    , _accountId(id)
    , _manager(manager)
    , _storage(std::make_shared<Storage>())
{
    for (const char* key : {ChannelModeKey, DirectModeKey, GroupModeKey})
        connect(MLOptions::instance()->optionObject(key, 0), &MLOptionObject::changed,
                this, [this] { emit threadModeChanged({}); });
    _retryTimer.setSingleShot(true);
    connect(&_retryTimer, &QTimer::timeout, this, &Account::retryNow);
    _sidebarCacheTimer.setSingleShot(true);
    connect(&_sidebarCacheTimer, &QTimer::timeout, this, &Account::saveSidebarCache);
}

Account::~Account()
{
    _retryTimer.stop();
    _sidebarCacheTimer.stop();
    saveSidebarCache();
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
        const QJsonValue value = it.value();
        const BackendUserPreferences preference{WorkspaceLayout::savedSearchCategory(), it.key(), value.toString()};
        if (value.isNull())
            session->preferences().remove(preference);
        else
            session->preferences().set(preference);
    }
}

PostRepository& Account::posts()
{
    if (!_posts)
        _posts = std::make_unique<PostRepository>(*_storage, nullptr, &conversations());
    return *_posts;
}

ConversationAliasService& Account::aliases()
{
    if (!_aliases) _aliases = std::make_unique<ConversationAliasService>(*this);
    return *_aliases;
}

FollowingModel& Account::following()
{
    if (!_following)
        _following = std::make_unique<FollowingModel>(*_storage, conversations());
    return *_following;
}

ConversationsManager& Account::conversations()
{
    if (!_conversations) {
        _conversations = std::make_unique<ConversationsManager>(*_storage);
        _conversations->loadNotificationRules(_accountId);
        connect(_conversations.get(), &ConversationsManager::categoriesChanged, this, &Account::scheduleSidebarCache);
        connect(_conversations.get(), &ConversationsManager::channelActivityChanged, this, &Account::scheduleSidebarCache);
        connect(_conversations.get(), &ConversationsManager::channelActivityReset, this, &Account::scheduleSidebarCache);
        connect(_conversations.get(), &ConversationsManager::channelMutedChanged, this, &Account::scheduleSidebarCache);
    }
    return *_conversations;
}

PendingPostService& Account::outbox()
{
    if (!_outbox) {
        _outbox = std::make_unique<PendingPostService>(*_storage, drafts());
        _outbox->setAttachmentService(attachments());
        // HTTP and WebSocket confirmations converge here before the pending row is removed.
        connect(_outbox.get(), &PendingPostService::postConfirmed, this,
                [this](const QString& id, const QString& serverId) {
            const auto* post = _outbox->pendingPost(id);
            if (!post || serverId.isEmpty() || post->wireMessage.isEmpty()) return;
            const auto text = post->props.contains(QString::fromLatin1(PostProps::ReplyToPostId))
                ? QuotedReplyFormat::stripFallback(post->wireMessage) : post->wireMessage;
            ReactionUsageTracker::instance(_storage->serverEndpoint()).recordMessage(text, _emojiRegistry);
        });
    }
    return *_outbox;
}

DraftService& Account::drafts()
{
    if (!_drafts)
        _drafts = std::make_unique<DraftService>(*_storage);
    return *_drafts;
}

bool Account::saveServerSettings(const QString& name, const QStringList& mirrors)
{
    return _manager.saveServerSettings(id(), name, mirrors);
}

AppNavigationService& Account::navigation()
{
    if (!_navigation) {
        _navigation = std::make_unique<AppNavigationService>(*_storage, posts());
        _navigation->mirrorUrls = [this] {
            const auto* saved = record();
            return saved ? saved->mirrors : QStringList{};
        };
        _navigation->latestResponseEnabled = [this](const QString& channel) {
            return threadMode(channel) == ThreadDisplayMode::LatestResponse;
        };
        _navigation->inlineThreadsEnabled = [this](const QString& channel) { return inlineThreads(channel); };
    }
    return *_navigation;
}

AttachmentService& Account::attachments()
{
    if (!_attachments)
        _attachments = std::make_unique<AttachmentService>();
    return *_attachments;
}

static QString inlineThreadsKey(const QString& account, const QString& channel)
{
    return QStringLiteral("inlineThreads/") + QString::fromLatin1(account.toUtf8().toHex())
        + QLatin1Char('/') + channel;
}

bool Account::inlineThreads(const QString& channelId) const
{
    return threadMode(channelId) == ThreadDisplayMode::Inline;
}

ThreadDisplayMode Account::defaultThreadMode(const QString& channelId) const
{
    const auto* channel = storage()->getChannelById(channelId);
    const auto key = channel && channel->type == BackendChannel::directChannel ? DirectModeKey
        : channel && channel->type == BackendChannel::groupChannel ? GroupModeKey : ChannelModeKey;
    const int mode = MLOptions::instance()->value<int>(key, 0);
    return mode >= 0 && mode <= 2 ? ThreadDisplayMode(mode) : ThreadDisplayMode::Classic;
}

ThreadDisplayMode Account::threadOverride(const QString& channelId) const
{
    const auto key = inlineThreadsKey(id(), channelId);
    auto* options = MLOptions::instance();
    const int mode = options->value<int>(key + "/mode",
        options->contains(key) ? int(options->value<bool>(key, false)) : -1);
    return mode >= 0 && mode <= 2 ? ThreadDisplayMode(mode) : ThreadDisplayMode::Default;
}

ThreadDisplayMode Account::threadMode(const QString& channelId) const
{
    const auto mode = threadOverride(channelId);
    return mode == ThreadDisplayMode::Default ? defaultThreadMode(channelId) : mode;
}

void Account::setThreadMode(const QString& channelId, ThreadDisplayMode mode)
{
    if (threadOverride(channelId) == mode) return;
    MLOptions::instance()->setValue(inlineThreadsKey(id(), channelId) + "/mode", int(mode));
    emit threadModeChanged(channelId);
}

AbstractPostSource* Account::createPostSource(BackendChannel& channel, const QString& rootId,
                                            QObject& owner, ChannelHistoryMode mode, bool latest)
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
    auto* source = OutboxPostSource::create(posts(), outbox(), channel, rootId, owner, mode, latest);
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
    if (_state == AccountConnectionState::Connected && state == AccountConnectionState::Disconnected) {
        // prepareForLogout() detaches the projection before the retirement
        // acknowledgement. Capture the complete snapshot while it is live.
        _sidebarCacheTimer.stop();
        saveSidebarCache();
    }
    qCInfo(accountRestoreLog) << "ACCOUNT_STATE" << id()
        << stateName(_state) << "->" << stateName(state)
        << "session=" << bool(_session) << "manualPause=" << _manuallyDisconnected;
    _state = state;
    emit stateChanged();
}

Backend* Account::createPendingBackend(const QString& explicitServer, bool restoreSaved)
{
    if (_session)
        return nullptr;
    const auto* configuration = record();
    const QString expectedIdentity = configuration && configuration->hasConnectionIdentity()
        ? accountIdentityKey(explicitServer.isEmpty() ? configuration->serverBaseUrl : explicitServer,
                             configuration->serverUserId)
        : QString();
    const auto checkIdentity = [this, expectedIdentity](const QString& server, const QString& userId) -> LoginFailure {
        const QString key = accountIdentityKey(server, userId);
        if (key.isEmpty() || (!expectedIdentity.isEmpty() && expectedIdentity != key))
            return {tr("Account identity mismatch."), {}};
        const auto* existing = _manager.findIdentity(server, userId);
        if (existing && existing != this)
            return {tr("This account is already configured."), {}, existing->id()};
        // A PAT authenticates /users/me independently of the typed login.
        // Never let another user take over an existing session-token key.
        const auto* saved = record();
        if (saved && saved->hasPendingConfiguration()) {
            const auto tokenKey = SessionTokenStore::keyFor(server, saved->connectionLogin());
            for (const auto& other : _manager.layout().accounts) {
                if (other.id != id() && other.hasConnectionIdentity()
                    && SessionTokenStore::keyFor(other.serverBaseUrl, other.loginName) == tokenKey)
                    return {tr("This login already belongs to another account."), {}};
            }
        }
        return {};
    };
    const QPointer<Backend> created(new Backend(this, _storage, checkIdentity));
    if (!_sidebarCache && !expectedIdentity.isEmpty() && _storage->teams.empty()
        && _storage->channels.isEmpty()) {
        _sidebarCache = std::make_unique<SidebarCache>(id());
        std::function<void()> ready;
        if (restoreSaved) {
            ready = [this, created, expectedIdentity] {
                const auto* saved = record();
                // A locked keyring may have scheduled a retry before disk I/O
                // completed. The profile still owns this saved identity.
                const bool retrying = _state == AccountConnectionState::Unavailable
                    && _retryTimer.isActive() && _manager.activeProfileAccountIds().contains(id());
                if ((!retrying && (!created || pendingBackend() != created.data())) || !saved
                    || accountIdentityKey(saved->serverBaseUrl, saved->serverUserId) != expectedIdentity)
                    return;
                loadSidebarCache(expectedIdentity, saved->serverUserId);
            };
        }
        _sidebarCache->prefetch(std::move(ready));
    }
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

BackendLoginData Account::retryCredentials() const
{
    BackendLoginData data;
    if (const auto* saved = record()) {
        data.domain = saved->connectionServer();
        data.username = saved->connectionLogin();
        if (data.domain == _retryCredentials.domain && data.username == _retryCredentials.username)
            return _retryCredentials;
    }
    return data;
}

bool Account::saveConfiguration(const QString& server, const QString& login,
                                const QString& name, const QStringList& mirrors)
{
    if (_manager._invalidCatalog || _manager.account(id()) != this || _session
        || _manager._retirements.contains(id()))
        return false;
    const auto* previous = record();
    auto label = name.trimmed().isEmpty() ? savedAccountName(previous) : name;
    if (label.isEmpty())
        label = defaultAccountName(server, login);
    if (previous && previous->hasPendingConfiguration() && previous->connectionServer() == server
        && previous->connectionLogin() == login && previous->name == label
        && previous->connectionMirrors() == mirrors)
        return true;
    WorkspaceLayout updated = _manager.layout();
    if (!updated.configureAccount(id(), server, login, label, mirrors))
        return false;

    cancelRetry();
    if (_retryCredentials.domain != server || _retryCredentials.username != login) {
        clearRetryCredentials();
        _lastLoginFailure = {};
    }
    _manager.commitLayout(std::move(updated));
    if (_manager.account(id()) != this || _session)
        return false;
    setState(AccountConnectionState::AuthenticationRequired);
    return true;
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
                    bool allowServerChange, std::optional<QStringList> mirrors)
{
    if (_session && !_readingSavedToken) {
        if (done) done(false, {});
        return;
    }
    _lastLoginFailure = {};
    if (validateCredentials(credentials) != CredentialError::None) {
        _lastLoginFailure = {tr("Invalid server or credentials."), {}};
        if (done) done(false, {});
        return;
    }
    // Explicit credentials supersede a keyring lookup, never a live login.
    // The read callback checks the pending Backend before applying its result.
    // Migration probes must never leave a catalog behind on failure.
    const bool interactive = persistence == TokenPersistence::BestEffort;
    const auto* previous = record();
    const bool configure = interactive && (!previous || !previous->hasConnectionIdentity()
        || previous->hasPendingConfiguration() || previous->serverBaseUrl != credentials.domain
        || previous->loginName != credentials.username
        || (!displayName.isEmpty() && displayName != previous->name)
        || (mirrors && *mirrors != previous->mirrors));
    if (configure && previous && previous->hasConnectionIdentity() && !allowServerChange
        && accountIdentityKey(previous->serverBaseUrl, previous->serverUserId)
           != accountIdentityKey(credentials.domain, previous->serverUserId)) {
        _lastLoginFailure = {tr("Account identity mismatch."), {}};
        if (done) done(false, {});
        return;
    }
    if (configure && !mirrors)
        mirrors = previous ? previous->connectionMirrors() : QStringList();
    if (_readingSavedToken)
        retireSession();
    if (configure) {
        const bool saved = saveConfiguration(credentials.domain, credentials.username, displayName, *mirrors);
        // Publishing the layout and state can synchronously trigger removal,
        // another edit or a new sign-in. Only submit the current form.
        const auto* current = record();
        if (!saved || _session || !current || current->connectionServer() != credentials.domain
            || current->connectionLogin() != credentials.username || current->connectionMirrors() != *mirrors) {
            if (!_session && _manager.account(id()) == this) {
                _lastLoginFailure = {tr("Could not save server settings."), {}};
                setState(AccountConnectionState::AuthenticationRequired);
            }
            if (done) done(false, {});
            return;
        }
    }
    cancelRetry();
    auto* session = createPendingBackend(allowServerChange ? credentials.domain : QString());
    if (!session) {
        if (done) done(false, {});
        return;
    }
    const QPointer<Account> guard(this);
    const QPointer<Backend> pending(session);
    session->login(credentials, [guard, pending, credentials, displayName, persistence,
                                 allowServerChange, mirrors, done = std::move(done)](const QString& token) {
        if (!guard || !pending || guard->pendingBackend() != pending.data())
            return;
        if (token.isEmpty()) {
            const auto failure = pending->lastLoginFailure();
            guard->_lastLoginFailure = failure;
            if (persistence == TokenPersistence::BestEffort)
                guard->_retryCredentials = credentials;
            guard->cancelPending(failure.unavailable || pending->lastLoginFailureTransient()
                ? AccountConnectionState::Unavailable : AccountConnectionState::AuthenticationRequired);
            if (done) done(false, failure.duplicateAccountId);
            return;
        }
        const QString server = pending->networkSession().host();
        const auto loginName = credentials.username;

        const auto complete = [guard, pending, loginName, displayName, persistence, allowServerChange, mirrors, done](bool stored) {
            if (!guard || !pending || guard->pendingBackend() != pending.data())
                return;
            if (!stored) {
                guard->_lastLoginFailure = {tr("Secure credential storage failed."), {}};
                guard->cancelPending(AccountConnectionState::Unavailable);
                if (done) done(false, {});
                return;
            }
            const bool accepted = guard->finishLogin(loginName, displayName,
                persistence == TokenPersistence::BestEffort, allowServerChange, mirrors);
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

bool Account::rememberSessionLocally()
{
    const auto* saved = record();
    auto* session = backend();
    if (!saved || !session || state() != AccountConnectionState::Connected) return false;
    const auto token = session->networkSession().token().toUtf8();
    const auto path = localTokenPath(id());
    if (token.isEmpty() || path.isEmpty()) return false;
    const auto data = LocalMessageCrypto::encrypt(token, localTokenKey(*saved), id().toUtf8());
    if (data.isEmpty() || data.size() > MaxLocalTokenBytes
        || !QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly)
        && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        && file.write(data) == data.size() && file.commit();
}

void Account::forgetLocalSession()
{
    const auto path = localTokenPath(id());
    if (!path.isEmpty() && QFile::exists(path) && !QFile::remove(path))
        qWarning("Could not remove local session token");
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
    const auto localToken = readLocalToken(*configuration);
    Backend* candidate = createPendingBackend({}, true);
    if (!candidate)
        return;

    const QPointer<Account> guard(this);
    const QPointer<Backend> session(candidate);
    const bool local = !localToken.isEmpty();
    auto verify = [guard, session, server, login, local](SessionTokenStore::ReadStatus status,
                                                        const QString& token) {
        if (!guard || !session || guard->pendingBackend() != session.data())
            return;
        guard->_readingSavedToken = false;
        qCInfo(accountRestoreLog) << (local ? "Local session lookup" : "Saved session keyring lookup")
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
        session->restoreLogin(credentials, [guard, session, local, server, login](const QString& token) {
            if (!guard || !session || guard->pendingBackend() != session.data())
                return;
            if (token.isEmpty()) {
                qCWarning(accountRestoreLog)
                    << "Saved session verification did not succeed for account"
                    << guard->id();
                if (local) guard->forgetLocalSession();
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
            // Promote a verified local token when the keyring becomes writable again.
            if (local && session && guard->backend() == session.data()) {
                SessionTokenStore::write(guard.data(), server, login, token,
                    [guard, session](bool success) {
                        if (success && guard && session && guard->backend() == session.data())
                            guard->forgetLocalSession();
                    });
            }
            qCInfo(accountRestoreLog) << "Session restored for account" << guard->id();
        });
    };
    if (local) {
        verify(SessionTokenStore::ReadStatus::Found, localToken);
    } else {
        _readingSavedToken = true;
        SessionTokenStore::read(this, server, login, std::move(verify));
    }
}

void Account::restoreFailed(bool retryable)
{
    qCInfo(accountRestoreLog) << "ACCOUNT_RESTORE_FAILED" << id()
        << "retryable=" << retryable;
    if (!retryable) {
        if (pendingBackend())
            retireSession();
        // A rejected saved identity invalidates this account's seed, including
        // a disk read whose completion is still queued on the account thread.
        clearSidebarCache();
        if (!_storage->teams.empty() || !_storage->channels.isEmpty()) {
            clearSessionServices();
            _storage->reset();
            emit sidebarSnapshotChanged();
        }
    }
    cancelPending(retryable ? AccountConnectionState::Unavailable
                            : AccountConnectionState::AuthenticationRequired);
    // State observers may have changed the profile synchronously.
    if (retryable && state() == AccountConnectionState::Unavailable
        && _manager.activeProfileAccountIds().contains(id())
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
    connect(session, &Backend::onAllTeamChannelsPopulated, this, &Account::scheduleSidebarCache);
    connect(session, &Backend::onWebSocketConnect, this, &Account::scheduleSidebarCache);
    connect(&UserProfileService::instance(*session), &UserProfileService::profileResolved,
            this, &Account::scheduleSidebarCache);
    auto& preferences = session->preferences();
    connect(&preferences, &UserPreferencesSync::snapshotReceived, this, [this, session](const QJsonArray& values) {
        if (backend() == session)
            applySavedSearchPreferences(values, true);
    });
    connect(&preferences, &UserPreferencesSync::changed, this,
            [this, session](const QJsonArray& values, bool deleted) {
        if (backend() == session)
            applySavedSearchPreferences(values, false, deleted);
    });
    connect(&preferences, &UserPreferencesSync::writeFinished, this,
            [this, session](const QString& category, const QString& key, const QJsonValue& value, bool ok) {
        if (backend() == session && ok && category == WorkspaceLayout::savedSearchCategory()
            && _manager._layout.acknowledgeSavedSearch(id(), key, value))
            _manager.persist();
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
                          bool allowServerChange, std::optional<QStringList> mirrors)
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
    if (displayName.isEmpty() && previous && previous->hasPendingConfiguration())
        displayName = savedAccountName(previous);
    if (displayName.isEmpty())
        displayName = defaultAccountName(server, session->getLoginUser().username);
    if (!_manager.confirmIdentity(this, server, userId, loginName, displayName, allowServerChange, mirrors))
        return false;

    clearRetryCredentials();
    _lastLoginFailure = {};
    if (persistToken) forgetLocalSession();
    const auto identity = accountIdentityKey(server, userId);
    loadSidebarCache(identity);
    bindSessionServices(session);
#ifdef MATTERLEAST_HAS_DIRECTORY
    auto* directory = new ActiveDirectory(*session, id(), identity);
    if (_sidebarCache) {
        directory->restoreNames(_sidebarCache->directorySeed);
        _sidebarCache->directorySeed = {};
    }
    connect(directory, &ActiveDirectory::changed, this, &Account::scheduleSidebarCache);
#endif
    _manuallyDisconnected = false;
    cancelRetry();
    observeBackend(session);
    setState(AccountConnectionState::Connected);
    if (persistToken) {
        const QString token = session->networkSession().token();
        if (!token.isEmpty()) {
            SessionTokenStore::write(this, server, loginName, token,
                [guard = QPointer<Account>(this), current = QPointer<Backend>(session),
                 previousServer, previousLogin, server, loginName]
                (bool success) {
                if (!guard) return;
                if (!success) {
                    if (current && guard->backend() == current.data()
                        && guard->state() == AccountConnectionState::Connected)
                        emit guard->_manager.tokenStorageFailed(guard.data(), current.data());
                    return;
                }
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

void Account::loadSidebarCache(const QString& identity, const QString& savedUserId)
{
    // A saved identity can seed presentation, never login or cache writes.
    const bool provisional = !savedUserId.isEmpty();
    if (identity.isEmpty() || (provisional && _storage->loginUser)
        || (!provisional && !_storage->loginUser))
        return;
    const auto scope = QString::fromLatin1(
        QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex());
    if (_sidebarCache && !_sidebarCache->scope.isEmpty() && scope != _sidebarCache->scope)
        clearSidebarCache();
    if (!provisional)
        _sidebarCacheIdentity = scope;
    if (!_sidebarCache)
        _sidebarCache = std::make_unique<SidebarCache>(id());
    _sidebarCache->scope = scope;
    _sidebarCache->plugins.changed = [this] { scheduleSidebarCache(); };
    if (!_storage->teams.empty() || !_storage->channels.isEmpty())
        return;
    const auto snapshot = _sidebarCache->takeSeed();
    if (snapshot.value("version").toInt() != 1
        || snapshot.value("identity").toString() != scope || !snapshot.value("sidebar").isObject())
        return;
    const auto extensions = snapshot.value("extensions").toObject();
    _sidebarCache->plugins.restore(extensions.value("plugins").toObject());
#ifdef MATTERLEAST_HAS_DIRECTORY
    _sidebarCache->directoryKey = ActiveDirectory::settingsKey(id(), identity);
    _sidebarCache->directorySeed = extensions.value("directory").toObject();
#endif
    conversations().restoreSidebarSnapshot(snapshot.value("sidebar").toObject(),
                                             snapshot.value("catalog").toObject(), savedUserId);
    if (provisional && (!_storage->teams.empty() || !_storage->channels.isEmpty()))
        emit sidebarSnapshotChanged();
}

void Account::recoverNotificationLabels()
{
    const auto* config = record();
    if (!config || !config->hasConnectionIdentity()) return;
    const auto identity = accountIdentityKey(config->serverBaseUrl, config->serverUserId);
    if (identity.isEmpty()) return;
    QSet<QString> missing;
    auto& service = conversations();
    for (const auto& id : service.notificationRuleIds(false))
        if (service.notificationChannelName(id).isEmpty()) missing.insert(id);
    if (missing.isEmpty()) return;

    // Read only matching labels. Do not consume the login seed or admit cached channels.
    QThreadPool::globalInstance()->start(QRunnable::create(
        [guard = QPointer<Account>(this), path = sidebarCachePath(id()), identity, missing] {
            const auto snapshot = QJsonDocument::fromJson(SidebarCache::read(path)).object();
            const auto scope = QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex();
            if (snapshot.value("version").toInt() != 1
                || snapshot.value("identity").toString() != QString::fromLatin1(scope)) return;
            const auto channels = snapshot.value("catalog").toObject().value("channels").toArray();
            QHash<QString, QString> names;
            for (const auto& row : channels) {
                const auto channel = row.toObject();
                const auto id = channel.value("id").toString();
                if (!missing.contains(id)) continue;
                const auto name = channel.value("display_name").toString();
                if (channel.value("type").toString() == QLatin1String("D")
                    && name == channel.value("name").toString()) continue;
                if (!name.isEmpty() && name != id) names.insert(id, name);
            }
            if (names.isEmpty()) return;
            QMetaObject::invokeMethod(QCoreApplication::instance(), [guard, identity, names] {
                const auto* record = guard ? guard->record() : nullptr;
                if (!record || accountIdentityKey(record->serverBaseUrl, record->serverUserId) != identity)
                    return;
                guard->conversations().restoreNotificationLabels(names);
            }, Qt::QueuedConnection);
        }));
}

PluginCache* Account::pluginCache() const
{
    auto* session = backend();
    return _sidebarCache && !_sidebarCacheIdentity.isEmpty() && session && session->loggedIn()
        ? &_sidebarCache->plugins : nullptr;
}

#ifdef MATTERLEAST_HAS_DIRECTORY
QString Account::directoryName(const BackendUser& user, bool request) const
{
    if (user.delete_at) return {};
    auto* directory = ActiveDirectory::forSession(backend());
    if (!directory) {
        if (!_sidebarCache || !user.cachedSidebarProfile) return {};
        return ActiveDirectory::provisionalName(_sidebarCache->directorySeed,
            _sidebarCache->directoryKey, user.username.toLower());
    }
    return directory->displayName(user, request);
}
#endif

void Account::flushSidebarCache()
{
    if (_sidebarCacheTimer.isActive()) {
        _sidebarCacheTimer.stop();
        saveSidebarCache();
    }
}

void Account::scheduleSidebarCache()
{
    if (!_sidebarCacheIdentity.isEmpty() && backend() && !_sidebarCacheTimer.isActive()) {
        // Capture the initial labels promptly, then bound the cost of taking
        // a full snapshot in busy workspaces. Suspension flushes pending work.
        _sidebarCacheTimer.start(_sidebarCache->captured ? 60000 : 5000);
    }
}

void Account::saveSidebarCache()
{
    const auto* session = backend();
    if (_sidebarCacheIdentity.isEmpty() || !session || !session->loggedIn()
        || !session->accountCatalogReady() || !_conversations || !_storage->loginUser)
        return;
    const auto sidebar = _conversations->sidebarSnapshot();
    if (sidebar.isEmpty())
        return;
    QJsonObject extensions;
    const auto plugins = _sidebarCache->plugins.snapshot();
    if (!plugins.isEmpty()) extensions.insert("plugins", plugins);
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (auto* directory = ActiveDirectory::forSession(backend())) {
        const auto names = directory->nameSnapshot();
        if (!names.isEmpty()) extensions.insert("directory", names);
    }
#endif
    _sidebarCache->save({{"version", 1}, {"identity", _sidebarCacheIdentity}, {"extensions", extensions},
                          {"catalog", _storage->sidebarCatalog()}, {"sidebar", sidebar}});
    _sidebarCache->captured = true;
}

void Account::clearSidebarCache()
{
    _sidebarCacheTimer.stop();
    _sidebarCacheIdentity.clear();
    _sidebarCache.reset();
    const auto path = sidebarCachePath(id());
    if (!path.isEmpty())
        QFile::remove(path);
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
    _readingSavedToken = false;
    _session.clear();
    emit typingReset();
    disconnect(&session->preferences(), nullptr, this, nullptr);
    disconnect(session, nullptr, this, nullptr);
    disconnect(this, nullptr, session, nullptr);
    // End all protocol work and detach from shared Storage synchronously.
    // QObject destruction is only memory reclamation, not a connection gate.
    session->retire();
    session->setParent(nullptr);
    session->deleteLater();
}
} // namespace Mattermost
