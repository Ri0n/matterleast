#pragma once
#include <optional>

#include "backend/ChannelHistoryMode.h"

#include <memory>
#include <functional>

#include <QObject>
#include <QPointer>
#include <QList>
#include <QSet>
#include <QString>
#include <QTimer>

#include "backend/emoji/EmojiRegistry.h"
#include "backend/LoginResponsePolicy.h"
#include "backend/types/BackendLoginData.h"
#include "workspaces/AccountConnectionState.h"
#include "workspaces/WorkspaceLayout.h"

// Account's own MOC precedes AccountManager's MOC in the aggregate TU.
// Complete the sessionChanged pointer type before Qt's metatype probe.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
Q_MOC_INCLUDE("backend/Backend.h")
#endif

namespace Mattermost {
class PluginCache;
class BackendUser;
class Backend;
class Storage;
class PostRepository;
class FollowingModel;
class ConversationsManager;
class PendingPostService;
class DraftService;
class AppNavigationService;
class AttachmentService;
class AccountManager;
class ConversationAliasService;
class BackendChannel;
class AbstractPostSource;
class AvatarService;

// Durable account identity with an optional network session. Account remains
// alive when its Backend is absent, disconnected or being authenticated.
class Account final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(int connectionState READ connectionStateInt NOTIFY stateChanged)
public:
    ~Account() override;

    bool inlineThreads(const QString& channelId) const;
    ThreadDisplayMode threadMode(const QString& channelId) const;
    ThreadDisplayMode threadOverride(const QString& channelId) const;
    ThreadDisplayMode defaultThreadMode(const QString& channelId) const;
    void setThreadMode(const QString& channelId, ThreadDisplayMode mode);
    QString id() const { return _accountId; }
    bool saveServerSettings(const QString& name, const QStringList& mirrors);
    const WorkspaceLayout::Account* record() const;
    Backend* backend() const;
    QVector<WorkspaceLayout::SavedSearch> savedSearches() const;
    bool saveSearch(const QString& teamId, const QString& terms, const QString& name);
    bool removeSavedSearch(const QString& searchId);
    // The same data store is retained across every network session.
    Storage* storage() const { return _storage.get(); }
    PostRepository& posts();
    FollowingModel& following();
    ConversationAliasService& aliases();
    ConversationsManager& conversations();
    PendingPostService& outbox();
    DraftService& drafts();
    AppNavigationService& navigation();
    AttachmentService& attachments();
    EmojiRegistry& emojiRegistry() { return _emojiRegistry; }
    const EmojiRegistry& emojiRegistry() const { return _emojiRegistry; }
    // One source chain per live presentation. A retired thread can transfer
    // its confirmed logical history to the bounded account-local idle cache.
    AbstractPostSource* createPostSource(BackendChannel& channel, const QString& rootId,
                                         QObject& owner, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed, bool latest = false);
    void retainThreadPostSource(BackendChannel& channel, AbstractPostSource& source);
    bool loginInProgress() const { return _state == AccountConnectionState::Connecting; }
    bool readingSavedToken() const { return _readingSavedToken; }
    const LoginFailure& lastLoginFailure() const { return _lastLoginFailure; }
    // Login is a transition of an existing Account, not a registration.
    enum class CredentialError { None, InvalidServer, MissingCredentials };
    static CredentialError validateCredentials(const BackendLoginData& credentials);
    BackendLoginData retryCredentials() const;
    void clearRetryCredentials() { _retryCredentials = {}; }
    bool saveConfiguration(const QString& server, const QString& login,
                           const QString& name, const QStringList& mirrors);
    void cancelLogin();
    enum class TokenPersistence { BestEffort, AlreadyStored, Required };
    void login(BackendLoginData credentials, QString displayName,
               std::function<void(bool, QString)> done = {},
               TokenPersistence persistence = TokenPersistence::BestEffort,
                bool allowServerChange = false, std::optional<QStringList> mirrors = std::nullopt);
    AccountConnectionState state() const { return _state; }
    int connectionStateInt() const { return static_cast<int>(_state); }
    bool rememberSessionLocally();
    void flushSidebarCache();
    PluginCache* pluginCache() const;
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
    QString directoryName(const BackendUser& user, bool request) const;
#endif
    void recoverNotificationLabels();

signals:
    void threadModeChanged(const QString& channelId);
    void stateChanged();
    void savedSearchesChanged();
    // Published only for authenticated sessions, and cleared on retirement.
    void sessionChanged(Backend* session);
    void sidebarSnapshotChanged();
    // Optional frontend services invalidate account-bound data before retirement.
    void retainedDataClearing();
    void typingReset();

private:
    friend class AccountManager;
    friend class AccountTestSession;
    friend class AvatarService;
    Account(const QString& id, AccountManager& manager);
    void setState(AccountConnectionState state);
    Backend* pendingBackend() const;
    Backend* createPendingBackend(const QString& explicitServer = {}, bool restoreSaved = false);
    bool finishLogin(QString loginName, QString displayName, bool persistToken,
                     bool allowServerChange = false, std::optional<QStringList> mirrors = std::nullopt);
    void forgetLocalSession();
    void restoreSavedSession();
    void restoreFailed(bool retryable);
    // Credential-store availability is not a network retry. Backend owns
    // all retries after saved credentials have been obtained.
    void scheduleRetry();
    void cancelRetry(bool resetFailures = true);
    void retryNow();
    void onNetworkChanged();
    void bindSessionServices(Backend* session);
    void flushSavedSearches();
    void applySavedSearchPreferences(const QJsonArray& preferences, bool snapshot, bool deleted = false);
    void observeBackend(Backend* session);
    void cancelPending(AccountConnectionState nextState);
    void suspendBackend();
    void releaseBackend();
    void retireSession();
    void clearSessionServices();
    void loadSidebarCache(const QString& identity, const QString& savedUserId = {});
    void scheduleSidebarCache();
    void saveSidebarCache();
    void clearSidebarCache();
    void clearIdleThreadSources();
    struct IdleThreadSource {
        QPointer<BackendChannel> channel;
        QString rootId;
        QPointer<AbstractPostSource> source;
    };
    QList<IdleThreadSource> _idleThreadSources;

    const QString _accountId;
    AccountManager& _manager;
    AccountConnectionState _state = AccountConnectionState::Disconnected;
    const std::shared_ptr<Storage> _storage;
    EmojiRegistry _emojiRegistry;
    std::unique_ptr<PostRepository> _posts;
    std::unique_ptr<ConversationsManager> _conversations;
    std::unique_ptr<FollowingModel> _following;
    std::unique_ptr<ConversationAliasService> _aliases;
    std::unique_ptr<DraftService> _drafts;
    std::unique_ptr<PendingPostService> _outbox;
    std::unique_ptr<AppNavigationService> _navigation;
    std::unique_ptr<AttachmentService> _attachments;
    // The only owned session. Connecting hides its unverified identity.
    QPointer<Backend> _session;
    bool _readingSavedToken = false;
    QTimer _retryTimer;
    QTimer _sidebarCacheTimer;
    QString _sidebarCacheIdentity;
    struct SidebarCache;
    std::unique_ptr<SidebarCache> _sidebarCache;
    int _retryFailures = 0;
    bool _manuallyDisconnected = false;
    LoginFailure _lastLoginFailure;
    BackendLoginData _retryCredentials;
    // Only the optional graphics library constructs this service. Keep its
    // destruction ahead of Storage without exposing GUI methods in core.
    mutable std::unique_ptr<QObject> _avatars;
};

} // namespace Mattermost
