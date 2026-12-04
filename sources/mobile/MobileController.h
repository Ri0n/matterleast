// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QPointer>
#include <QModelIndex>
#include <QUrl>
#include <QAbstractItemModel>
#include <QSortFilterProxyModel>
#include <QTimer>
#include <QThread>
#include <QJsonObject>
#include "navigation/NavigationTabsModel.h"
#include "navigation/ViewNavigationSession.h"
#include "backend/PostResidencyLease.h"
#include "backend/PostCreateService.h"
#include "backend/PostPriority.h"
#include "notifications/NotificationTarget.h"

#include "MobileTimelineModel.h"
#include "MobileCollectionModel.h"
#include "MobileDirectoryModel.h"
#include "MobileUserPicker.h"
#include "application/UserGroupsModel.h"
#include "backend/Account.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/SidebarChannelSources.h"
#include "channel-tree/SidebarQueueSources.h"

namespace Mattermost {

class AccountManager;
class ComposerAutocomplete;
class VoiceMessageRecorder;
struct DraftEntry;

// Presentation filter only: the source tree keeps all account/team nodes.
class MobileSidebarProxy final : public QSortFilterProxyModel
{
public:
    using TeamKey = QPair<QString, QString>;
    const TeamKey& selectedTeam() const { return _selectedTeam; }
    void selectTeam(const TeamKey& team);
protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;
private:
    TeamKey _selectedTeam;
};

class MobileController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* workspace READ workspace CONSTANT)
    Q_PROPERTY(bool hasAccounts READ hasAccounts NOTIFY accountsChanged)
    Q_PROPERTY(QAbstractItemModel* timeline READ timeline CONSTANT)
    Q_PROPERTY(QAbstractItemModel* sidebar READ sidebar CONSTANT)
    Q_PROPERTY(QAbstractItemModel* collection READ collection CONSTANT)
    Q_PROPERTY(QAbstractItemModel* directory READ directory CONSTANT)
    Q_PROPERTY(QObject* userPicker READ userPicker CONSTANT)
    Q_PROPERTY(QObject* userGroups READ userGroups CONSTANT)
    Q_PROPERTY(QAbstractItemModel* queue READ queue CONSTANT)
    Q_PROPERTY(int queueMode READ queueMode NOTIFY queueChanged)
    Q_PROPERTY(bool unreadFollowing READ unreadFollowing NOTIFY queueChanged)
    Q_PROPERTY(bool unreadChannels READ unreadChannels NOTIFY queueChanged)
    Q_PROPERTY(bool unreadMuted READ unreadMuted NOTIFY queueChanged)
    Q_PROPERTY(bool sidebarEmpty READ sidebarEmpty NOTIFY channelsChanged)
    Q_PROPERTY(QString sidebarTeamTitle READ sidebarTeamTitle NOTIFY sidebarTeamChanged)
    Q_PROPERTY(QString sidebarTeamIdentity READ sidebarTeamIdentity NOTIFY sidebarTeamChanged)
    Q_PROPERTY(QModelIndex sidebarTeamRootIndex READ sidebarTeamRootIndex NOTIFY sidebarTeamChanged)
    Q_PROPERTY(int sidebarTeamCount READ sidebarTeamCount NOTIFY sidebarTeamChanged)
    Q_PROPERTY(int sidebarTeamPosition READ sidebarTeamPosition NOTIFY sidebarTeamChanged)
    Q_PROPERTY(QString accountId READ accountId NOTIFY accountChanged)
    Q_PROPERTY(QString channelId READ channelId NOTIFY channelChanged)
    Q_PROPERTY(QString rootId READ rootId NOTIFY channelChanged)
    Q_PROPERTY(bool canHistoryBack READ canHistoryBack NOTIFY historyChanged)
    Q_PROPERTY(bool canHistoryForward READ canHistoryForward NOTIFY historyChanged)
    Q_PROPERTY(QString channelTitle READ channelTitle NOTIFY channelChanged)
    Q_PROPERTY(QString channelProfileId READ channelProfileId NOTIFY channelChanged)
    Q_PROPERTY(bool channelMuted READ channelMuted NOTIFY channelChanged)
    Q_PROPERTY(bool canCopyChannelReference READ canCopyChannelReference NOTIFY channelChanged)
    Q_PROPERTY(bool threadFollowing READ threadFollowing NOTIFY threadFollowChanged)
    Q_PROPERTY(bool canToggleThreadFollowing READ canToggleThreadFollowing NOTIFY threadFollowChanged)
    Q_PROPERTY(QString server READ server NOTIFY accountChanged)
    Q_PROPERTY(QString loginName READ loginName NOTIFY accountChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString conversationNotice READ conversationNotice NOTIFY conversationNoticeChanged)
    Q_PROPERTY(quint64 postActionRevision READ postActionRevision NOTIFY postActionsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap notification READ notification NOTIFY notificationChanged)
    Q_PROPERTY(bool canSend READ canSend NOTIFY accountChanged)
    Q_PROPERTY(QVariantMap composerDraft READ composerDraft NOTIFY draftChanged)
    Q_PROPERTY(QVariantMap composerPriority READ composerPriority NOTIFY composerPriorityChanged)
    Q_PROPERTY(bool importingFiles READ importingFiles NOTIFY importingFilesChanged)
    Q_PROPERTY(bool voiceBusy READ voiceBusy NOTIFY voiceChanged)
    Q_PROPERTY(bool voiceRecording READ voiceRecording NOTIFY voiceChanged)
    Q_PROPERTY(QString voiceElapsed READ voiceElapsed NOTIFY voiceChanged)
    Q_PROPERTY(QString typingText READ typingText NOTIFY typingChanged)
    Q_PROPERTY(quint64 avatarRevision READ avatarRevision NOTIFY avatarsChanged)
    Q_PROPERTY(quint64 profileRevision READ profileRevision NOTIFY profilesChanged)
    Q_PROPERTY(quint64 emojiRevision READ emojiRevision NOTIFY emojisChanged)
    Q_PROPERTY(QObject* attachmentService READ attachmentService NOTIFY accountChanged)
public:
    explicit MobileController(AccountManager& manager);
    ~MobileController() override;
    QAbstractItemModel* workspace() const;
    void restoreWorkspaceSelection();
    void saveViewportBookmark();
    void setApplicationActive(bool active);
    void checkpointForSuspend();
    bool notificationDestinationVisible(const Backend& session, const QString& channel, const QString& root) const;
    void receiveNotification(const QString& title, const QString& body, const NotificationTarget& target);
    void clearSessionNotification(const QObject& session);
    QVariantMap notification() const { return _notification; }
    Q_INVOKABLE void setNotificationViewVisible(bool visible) { _notificationViewVisible = visible; }
    Q_INVOKABLE void dismissNotification(const QString& token);
    Q_INVOKABLE void activateNotification(const QString& token);
    Q_INVOKABLE void cancelViewportRestore();
    bool hasAccounts() const;
    QAbstractItemModel* timeline() { return &_timeline; }
    QAbstractItemModel* sidebar() { return &_sidebarProxy; }
    QString sidebarTeamTitle() const;
    QString sidebarTeamIdentity() const;
    QModelIndex sidebarTeamRootIndex() const;
    int sidebarTeamCount() const;
    int sidebarTeamPosition() const;
    Q_INVOKABLE bool switchSidebarTeam(bool forward);
    Q_INVOKABLE QVariantMap sidebarTeamTarget() const;
    QAbstractItemModel* collection() { return &_collection; }
    QAbstractItemModel* directory() { return &_directory; }
    Q_INVOKABLE QVariantList directoryTeams() const;
    Q_INVOKABLE void requestJoinableTeams(const QString& account, const QString& request);
    Q_INVOKABLE void joinSelectedTeam(const QString& account, const QString& team, const QString& request);
    Q_INVOKABLE void openPublicDirectory(const QString& account, const QString& team);
    Q_INVOKABLE void openMemberDirectory();
    QObject* userPicker() { return &_userPicker; }
    QObject* userGroups() { return &_userGroups; }
    Q_INVOKABLE void openUserGroups(const QString& account);
    Q_INVOKABLE QVariantList pickerAccounts() const;
    Q_INVOKABLE void openConversationPicker(const QString& account);
    Q_INVOKABLE void openInvitePicker();
    QAbstractItemModel* queue() { return &_queueModel; }
    int queueMode() const { return _queueMode; }
    bool unreadFollowing() const { return _unreadFilters.following; }
    bool unreadChannels() const { return _unreadFilters.channels; }
    bool unreadMuted() const { return _unreadFilters.muted; }
    Q_INVOKABLE void setQueueMode(int mode);
    Q_INVOKABLE void setUnreadFilters(bool following, bool channels, bool muted);
    Q_INVOKABLE void activateQueueEntry(const QString& account, const QString& channel, const QString& thread);
    bool sidebarEmpty() const { return _sidebarModel.rowCount() == 0; }
    QString accountId() const;
    QString channelId() const;
    QString rootId() const { return _rootId; }
    QString channelTitle() const;
    QString channelProfileId() const;
    bool channelMuted() const;
    bool canCopyChannelReference() const;
    Q_INVOKABLE void toggleChannelMuted();
    Q_INVOKABLE void copyChannelReference();
    Q_INVOKABLE QVariantMap channelDetails() const;
    Q_INVOKABLE void saveChannelTopic(const QString& context, const QString& request, const QString& topic);
    Q_INVOKABLE void setChannelFavorite(const QString& context, const QString& request, bool favorite);
    Q_INVOKABLE void leaveCurrentChannel(const QString& context, const QString& request);
    Q_INVOKABLE void requestConversionTeams(const QString& context, const QString& request);
    Q_INVOKABLE void convertCurrentGroup(const QString& context, const QString& request,
        const QString& team, const QString& name, const QString& display);
    bool threadFollowing() const { return _threadFollowing; }
    bool canToggleThreadFollowing() const;
    Q_INVOKABLE void toggleThreadFollowing();
    QString server() const;
    QString loginName() const;
    QString status() const { return _status; }
    QString conversationNotice() const { return _conversationNotice; }
    quint64 postActionRevision() const { return _postActionRevision; }
    Q_INVOKABLE bool postActionPending(const QString& key, quint64 revision) const;
    Q_INVOKABLE QVariantMap pollDefinition(const QString& key, const QString& context) const;
    bool busy() const { return _busy; }
    bool canSend() const;
    QVariantMap composerDraft() const;
    QVariantMap composerPriority() const;
    Q_INVOKABLE bool setComposerPriority(const QString& context, const QString& priority,
                                         bool requestedAck, bool persistentNotifications);
    bool importingFiles() const { return _importThread != nullptr; }
    Q_INVOKABLE bool addDraftFiles(const QList<QUrl>& urls, const QString& context);
    Q_INVOKABLE void removeDraftFile(int index, const QString& path, const QString& context);
    Q_INVOKABLE QUrl draftImageSource(int index, const QString& path, const QString& context) const;
    Q_INVOKABLE QVariantMap makeInlineAttachment(const QString& text, int start, int end,
        int index, const QString& path, const QString& context) const;
    Q_INVOKABLE void clearDraftQuote(const QString& context);
    Q_INVOKABLE void finishRecoveredDraft(const QString& context);
    quint64 avatarRevision() const { return _avatarRevision; }
    quint64 profileRevision() const { return _profileRevision; }
    Q_INVOKABLE QString ownProfileId() const;
    Q_INVOKABLE QVariantMap userProfile(const QString& account, const QString& user, quint64 revision) const;
    Q_INVOKABLE void closeUserProfile();
    Q_INVOKABLE QVariantList customStatusSuggestions(const QVariantList& recent) const;
    Q_INVOKABLE void requestUserProfile(const QString& account, const QString& user);
    Q_INVOKABLE void requestRecentStatuses(const QString& account, const QString& user, const QString& request);
    Q_INVOKABLE void removeRecentStatus(const QString& account, const QString& user,
        const QString& request, const QVariantMap& row);
    Q_INVOKABLE QString profileExpiry(const QString& localDateTime) const;
    Q_INVOKABLE void openProfileConversation(const QString& account, const QString& user, const QString& request);
    Q_INVOKABLE void cancelProfileConversation(const QString& request);
    Q_INVOKABLE void setProfileAvailability(const QString& account, const QString& user,
        const QString& request, const QString& availability);
    Q_INVOKABLE void setProfileCustomStatus(const QString& account, const QString& user,
        const QString& request, const QString& emoji, const QString& text,
        const QString& duration, const QString& expiry);
    quint64 emojiRevision() const { return _emojiRevision; }
    Q_INVOKABLE QVariantMap emojiPresentation(const QString& name, quint64 revision);
    Q_INVOKABLE QVariantList rankedReactions(quint64 revision);
    Q_INVOKABLE QVariantList emojiChoices(const QString& search, int category, int skinTone, quint64 revision);
    Q_INVOKABLE void requestEmojiCatalog(const QString& search, int category);
    Q_INVOKABLE bool toggleReaction(const QString& key, const QString& name);
    Q_INVOKABLE QVariantMap beginForward(const QString& key, const QString& context);
    Q_INVOKABLE bool submitForward(const QString& context, const QString& target,
                                   const QString& comment, bool permalink);
    Q_INVOKABLE void searchForwardUsers(const QString& context, const QString& term);
    Q_INVOKABLE void abandonForward(const QString& context);
    QObject* attachmentService() const;
    Q_INVOKABLE QUrl avatarSource(const QString& userId, const QString& digest, quint64 revision);
    Q_INVOKABLE QUrl accountAvatarSource(const QString& account, const QString& userId, quint64 revision);
    Q_INVOKABLE void login(const QString& server, const QString& user, const QString& password);
    Q_INVOKABLE void selectAccount(const QString& id);
    Q_INVOKABLE void openWorkspace(const QString& viewId, const QString& accountId);
    Q_INVOKABLE void toggleServerConnection(const QString& viewId, const QString& accountId);
    Q_INVOKABLE QVariantMap serverDetails(const QString& accountId) const;
    Q_INVOKABLE void saveServerAlias(const QString& accountId, const QString& alias);
    Q_INVOKABLE void openChannel(const QString& id);
    Q_INVOKABLE void openThread(const QString& rootId);
    Q_INVOKABLE void openCollection(int mode);
    Q_INVOKABLE void openPinnedPosts();
    Q_INVOKABLE bool removePinnedEntry(const QString& key);
    Q_INVOKABLE void activateCollectionEntry(const QString& key);
    Q_INVOKABLE bool removeSavedEntry(const QString& key);
    Q_INVOKABLE void activateSidebar(const QModelIndex& index);
    Q_INVOKABLE void setConversationSearch(const QString& term);
    Q_INVOKABLE void setCategoryCollapsed(const QModelIndex& index, bool collapsed);
    Q_INVOKABLE QVariantMap sidebarCategoryTarget(const QModelIndex& index) const;
    Q_INVOKABLE bool setMergedDirectSorting(const QString& view, const QString& sorting);
    Q_INVOKABLE QVariantList sidebarCategoryTeams(const QString& account, const QString& channel) const;
    Q_INVOKABLE QVariantList sidebarCategoryOptions(const QString& account, const QString& team,
                                                   const QString& channel) const;
    Q_INVOKABLE void performSidebarCategoryAction(const QString& account, const QString& team,
        const QString& category, const QString& channel, const QString& action,
        const QString& value, const QString& request);
    Q_INVOKABLE void back();
    bool canHistoryBack() const;
    bool canHistoryForward() const;
    Q_INVOKABLE bool historyBack();
    Q_INVOKABLE bool historyForward();
    bool voiceBusy() const;
    bool voiceRecording() const;
    QString voiceElapsed() const;
    Q_INVOKABLE void startVoice(const QString& context);
    Q_INVOKABLE void finishVoice(bool sendRecording);
    Q_INVOKABLE QVariantMap composerCompletion(const QString& text, int cursor, const QString& context);
    Q_INVOKABLE void cancelComposerCompletion(const QString& context);
    Q_INVOKABLE QVariantMap composerLink(const QString& text, int start, int end,
                                        const QString& context) const;
    Q_INVOKABLE QVariantMap makeComposerLink(const QString& text, int start, int end,
        const QString& label, const QString& url, const QString& context) const;
    Q_INVOKABLE QString composerEmoji(const QString& name, const QString& context);
    Q_INVOKABLE QVariantMap formatComposer(const QString& text, int start, int end,
                                          const QString& command, const QString& context) const;
    Q_INVOKABLE void saveDraft(const QString& message, const QString& context);
    Q_INVOKABLE bool send(const QString& message, const QString& context);
    Q_INVOKABLE void retryPost(const QString& key);
    Q_INVOKABLE void openPostReference(const QString& key, const QString& target);
    Q_INVOKABLE QVariantMap postActionDetails(const QString& key) const;
    Q_INVOKABLE bool performPostAction(const QString& key, const QString& context,
                                       const QString& action, const QString& value = {});
    Q_INVOKABLE void invokeStructuredAction(const QString& key, const QString& action);
    Q_INVOKABLE void requestPoll(const QString& key, const QString& context, const QString& request);
    Q_INVOKABLE void votePoll(const QString& key, const QString& context, const QString& request, const QString& action);
    Q_INVOKABLE void createPoll(const QString& context, const QString& request, const QString& question,
        const QStringList& options, bool anonymous, bool anonymousCreator, bool progress,
        bool allowAdd, int maxVotes);
    Q_INVOKABLE void submitServerDialog(const QString& token, const QVariantList& values);
    Q_INVOKABLE void cancelServerDialog(const QString& token);
    Q_INVOKABLE void publishTyping();
    QString typingText() const;

signals:
    void accountsChanged();
    void accountChanged();
    void channelChanged();
    void historyChanged();
    void channelsChanged();
    void sidebarTeamChanged();
    void statusChanged();
    void conversationNoticeChanged();
    void postActionsChanged();
    void pollDefinitionChanged();
    void pollActionFinished(const QString& key, const QString& context, const QString& request,
                            bool success, bool management, const QString& error);
    void notificationChanged();
    void loginSucceeded();
    void draftChanged();
    void composerPriorityChanged();
    void composerCompletionsChanged();
    void importingFilesChanged();
    void voiceChanged();
    void avatarsChanged();
    void profilesChanged();
    void serverDialogOpened(const QString& token, const QVariantMap& presentation);
    void serverDialogInvalidated(const QString& token);
    void serverDialogFinished(const QString& token, bool success, const QString& error);
    void pollCreationFinished(const QString& context, const QString& request, bool success, const QString& error);
    void pollDetailsReceived(const QString& key, const QString& context, const QString& request,
                             const QVariantMap& details, const QString& error);
    void joinableTeamsReceived(const QString& request, const QVariantList& rows, const QString& error);
    void teamJoinFinished(const QString& request, bool success, const QString& error);
    void sidebarCategoryActionFinished(const QString& request, bool success, const QString& error);
    void recentStatusesReceived(const QString& account, const QString& user, const QString& request,
                                const QVariantList& rows);
    void profileActionFinished(const QString& account, const QString& user, const QString& request,
                               bool success, const QString& error);
    void emojisChanged();
    void typingChanged();
    void queueChanged();
    void threadFollowChanged();
    void channelActionFinished(const QString& context, const QString& request, bool success, const QString& error);
    void conversionTeamsReceived(const QString& context, const QString& request,
                                const QVariantList& rows, const QString& error);
    void postEditFinished(const QString& key, const QString& context, bool success);
    void forwardFinished(const QString& context, bool success, const QString& error);
    void forwardUsersFound(const QString& context, const QString& term, const QVariantList& rows);

private:
    void setStatus(const QString& status, bool busy = false);
    void clearNotification();
    void bindAccount(Account* account);
    void bindServerUi();
    void invalidateServerDialog();
    QString serverActionContext() const;
    void setConversationNotice(const QString& message);
    void clearConversationNotice();
    void clearPostActions();
    void openConversation(const QString& channelId, const QString& rootId, bool restoreBookmark = true);
    void closeCollection();
    ViewNavigationSession* historySession() const;
    ViewNavigationSession::Location currentHistoryLocation() const;
    void recordHistoryLocation();
    void saveHistoryLocation();
    bool historyStep(bool forward);
    bool historyLocationAvailable(const ViewNavigationSession::Location& location) const;
    bool presentHistoryLocation(const ViewNavigationSession::Location& location);
    bool _replayingHistory = false;
    void scheduleQueueRefresh();
    void refreshQueue();
    void cancelQueueNavigation();
    void cancelReferenceNavigation();
    void closeChannel(bool flush = true);
    void scheduleChannels();
    void refreshChannels();
    void refreshUnreadEdge();
    QString favoriteTeamContext() const;
    void bindThreadFollow();
    void resetThreadFollow();
    void restoreViewportBookmark(const NavigationTabsModel::ViewportAnchor& anchor);
    void flushReadCheckpoint();
    void resetReadCheckpoint();
    void clearSidebar();
    void syncVisibleAccounts();
    QList<MobileSidebarProxy::TeamKey> sidebarTeamKeys() const;
    void synchronizeSidebarTeam();
    bool bindVisibleAccount(const QString& id);
    const BackendPost* actionablePost(const QString& key) const;
    QString postActionContext() const;
    QString composerContext() const;
    void resetComposerPriority();
    DraftEntry currentDraft() const;
    void updateComposerDraft(const DraftEntry& entry);
    void refreshComposerQuote();
    void activateRecoveredDraft(const QString& key);
    void cancelVoice();
    void startVoiceGranted(const QString& context);
    AccountManager& _manager;
    SidebarTreeModel _sidebarModel;
    MobileSidebarProxy _sidebarProxy;
    SidebarChannelSources _sidebar;
    QStringList _visibleAccountIds;
    SidebarTreeNode* _sharedConversations = nullptr;
    QString _conversationSearch;
    MobileTimelineModel _timeline;
    MobileCollectionModel _collection;
    MobileDirectoryModel _directory;
    MobileUserPicker _userPicker;
    UserGroupsModel _userGroups;
    SidebarTreeModel _queueModel;
    SidebarQueueSources _queueSources;
    UnreadViewFilters _unreadFilters;
    int _queueMode = 0;
    bool _queueRefreshScheduled = false;
    QString _queueTargetChannel;
    quint64 _queueGeneration = 0;
    QString _collectionTarget;
    QString _referenceTarget;
    QString _collectionDraftRoot;
    QString _collectionRecoveredKey;
    QPointer<Backend> _serverUiSession;
    quint64 _serverActionEpoch = 0;
    quint64 _postActionRevision = 0;
    QSet<QString> _pendingPostActions;
    QString _conversationNotice;
    QTimer _conversationNoticeTimer;
    QMetaObject::Connection _serverDialogConnection;
    QString _serverDialogToken;
    QString _serverDialogUrl;
    QString _serverDialogTeam;
    QJsonObject _serverDialogDefinition;
    bool _serverDialogSubmitting = false;
    QPointer<Account> _account;
    QPointer<BackendChannel> _channel;
    QObject* _accountContext = nullptr;
    QObject* _channelContext = nullptr;
    QString _channelViewId;
    QString _rootId;
    QString _threadFollowTeam;
    QPointer<Backend> _threadFollowSession;
    QMetaObject::Connection _threadFollowConnection;
    quint64 _threadFollowGeneration = 0;
    bool _threadFollowKnown = false;
    bool _threadFollowing = false;
    bool _threadFollowBusy = false;
    QString _composerTeamContext;
    ComposerAutocomplete* _autocomplete = nullptr;
    QString _recoveryId;
    QString _emptyDraftQuote;
    QString _quoteLoadId;
    PostResidencyLease _quoteLease;
    quint64 _composerRevision = 0;
    PostPriority _composerPriority;
    QThread* _importThread = nullptr;
    VoiceMessageRecorder* _voice = nullptr;
    QString _voiceContext;
    qint64 _voiceElapsed = 0;
    bool _voicePermissionPending = false;
    quint64 _voicePermissionGeneration = 0;
    bool _updatingComposerDraft = false;
    QTimer _readCheckpointTimer;
    quint64 _readCheckpointGeneration = 0;
    quint64 _readCheckpointSentAt = 0;
    bool _readCheckpointInFlight = false;
    quint64 _restoreGeneration = 0;
    quint64 _navigationGeneration = 0;
    quint64 _avatarRevision = 0;
    quint64 _profileRevision = 0;
    QPointer<QObject> _profileContext;
    QString _profileConversationRequest;
    quint64 _emojiRevision = 0;
    std::optional<PostCreateService::ForwardSource> _forwardSource;
    QPointer<Backend> _forwardSession;
    QString _forwardContext;
    quint64 _forwardGeneration = 0;
    quint64 _forwardSearchGeneration = 0;
    QSet<QString> _forwardUserIds;
    bool _forwardSubmitting = false;
    bool _creatingPersonal = false;
    QString _status;
    bool _busy = false;
    bool _channelsScheduled = false;
    bool _applicationActive = false;
    bool _notificationViewVisible = false;
    QVariantMap _notification;
    NotificationTarget _notificationTarget;
    QTimer _notificationTimer;
    quint64 _notificationSerial = 0;
};

} // namespace Mattermost
