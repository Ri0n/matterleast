// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <functional>
#include <map>
#include <QPointer>
#include <QModelIndex>
#include <QPersistentModelIndex>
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

#include "chat-area/TimelineModel.h"
#include "chat-area/TimelineReadBinding.h"
#include "application/PostCollectionModel.h"
#include "MobileDirectoryModel.h"
#include "MobileUserPicker.h"
#include "application/UserGroupsModel.h"
#include "application/UserProfileModel.h"
#include "application/InteractiveDialogModel.h"
#include "application/ComposerDraftSession.h"
#include "application/ComposerQuoteModel.h"
#include "application/ThreadFollowModel.h"
#include "backend/Account.h"
#include "backend/ChannelBookmarks.h"
#include "workspaces/WorkspaceLayout.h"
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
    void selectTeam(const TeamKey& team, bool waitingForTeam);
    void refreshCollapsedFilter(bool searchActive);
protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;
private:
    TeamKey _selectedTeam;
    bool _waitingForTeam = false;
    bool _searchActive = false;
};

class BrowserSso;
class LoginHintProbe;

class MobileController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* workspace READ workspace CONSTANT)
    Q_PROPERTY(QString activeViewId READ activeViewId NOTIFY activeViewChanged)
    Q_PROPERTY(QObject* bookmarks READ bookmarks CONSTANT)
    Q_PROPERTY(bool hasAccounts READ hasAccounts NOTIFY accountsChanged)
    Q_PROPERTY(QAbstractItemModel* timeline READ timeline NOTIFY channelChanged)
    Q_PROPERTY(QAbstractItemModel* channelTimeline READ channelTimeline CONSTANT)
    Q_PROPERTY(QAbstractItemModel* threadTimeline READ threadTimeline CONSTANT)
    Q_PROPERTY(QAbstractItemModel* sidebar READ sidebar CONSTANT)
    Q_PROPERTY(QAbstractItemModel* collection READ collection CONSTANT)
    Q_PROPERTY(QAbstractItemModel* directory READ directory CONSTANT)
    Q_PROPERTY(QObject* userPicker READ userPicker CONSTANT)
    Q_PROPERTY(QObject* userGroups READ userGroups CONSTANT)
    Q_PROPERTY(QAbstractItemModel* queue READ queue CONSTANT)
    Q_PROPERTY(int queueMode READ queueMode NOTIFY queueChanged)
    Q_PROPERTY(QVariantMap pendingQueueEntry READ pendingQueueEntry NOTIFY pendingQueueEntryChanged)
    Q_PROPERTY(uint unreadQueueCount READ unreadQueueCount NOTIFY queueCountsChanged)
    Q_PROPERTY(bool activityMarkReadBusy READ activityMarkReadBusy NOTIFY queueChanged)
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
    Q_PROPERTY(bool personalConversation READ personalConversation NOTIFY channelChanged)
    Q_PROPERTY(bool channelMuted READ channelMuted NOTIFY channelChanged)
    Q_PROPERTY(bool canCopyChannelReference READ canCopyChannelReference NOTIFY channelChanged)
    Q_PROPERTY(QObject* postThreadFollow READ postThreadFollow CONSTANT)
    Q_PROPERTY(bool threadFollowing READ threadFollowing NOTIFY threadFollowChanged)
    Q_PROPERTY(bool canToggleThreadFollowing READ canToggleThreadFollowing NOTIFY threadFollowChanged)
    Q_PROPERTY(QStringList ssoProviders READ ssoProviders NOTIFY loginHintChanged)
    Q_PROPERTY(bool ssoPending READ ssoPending NOTIFY ssoChanged)
    Q_PROPERTY(bool awaitingSsoReturn READ awaitingSsoReturn NOTIFY ssoChanged)
    Q_PROPERTY(QString loginHint READ loginHint NOTIFY loginHintChanged)
    Q_PROPERTY(bool serverEditBusy READ serverEditBusy NOTIFY serverEditChanged)
    Q_PROPERTY(bool serverCredentialsEditable READ serverCredentialsEditable NOTIFY serverEditChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString statusDetails READ statusDetails NOTIFY statusChanged)
    Q_PROPERTY(QString conversationNotice READ conversationNotice NOTIFY conversationNoticeChanged)
    Q_PROPERTY(quint64 postActionRevision READ postActionRevision NOTIFY postActionsChanged)
    Q_PROPERTY(QStringList selectedPostIds READ selectedPostIds NOTIFY postSelectionChanged)
    Q_PROPERTY(bool selectedPostsDeletable READ selectedPostsDeletable NOTIFY postSelectionChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QVariantMap notification READ notification NOTIFY notificationChanged)
    Q_PROPERTY(bool callsSupported READ callsSupported NOTIFY callsSupportedChanged)
    Q_PROPERTY(bool canSend READ canSend NOTIFY accountChanged)
    Q_PROPERTY(bool scheduledPostsAvailable READ scheduledPostsAvailable NOTIFY accountChanged)
    Q_PROPERTY(bool scheduling READ scheduling NOTIFY schedulingChanged)
    Q_PROPERTY(int scheduledCount READ scheduledCount NOTIFY scheduledCountChanged)
    Q_PROPERTY(bool ktalkAvailable READ ktalkAvailable NOTIFY ktalkChanged)
    Q_PROPERTY(QVariantMap composerDraft READ composerDraft NOTIFY draftChanged)
    Q_PROPERTY(QVariantMap composerPriority READ composerPriority NOTIFY composerPriorityChanged)
    Q_PROPERTY(bool importingFiles READ importingFiles NOTIFY importingFilesChanged)
    Q_PROPERTY(bool voiceBusy READ voiceBusy NOTIFY voiceChanged)
    Q_PROPERTY(bool voiceRecording READ voiceRecording NOTIFY voiceChanged)
    Q_PROPERTY(QString voiceElapsed READ voiceElapsed NOTIFY voiceChanged)
    Q_PROPERTY(QString typingText READ typingText NOTIFY typingChanged)
    Q_PROPERTY(quint64 avatarRevision READ avatarRevision NOTIFY avatarsChanged)
    Q_PROPERTY(QObject* profileModel READ profileModel CONSTANT)
    Q_PROPERTY(QObject* interactiveDialog READ interactiveDialog CONSTANT)
    Q_PROPERTY(quint64 emojiRevision READ emojiRevision NOTIFY emojisChanged)
    Q_PROPERTY(QObject* markdownEmojiRegistry READ markdownEmojiRegistry NOTIFY emojisChanged)
    Q_PROPERTY(quint64 mentionRevision READ mentionRevision NOTIFY mentionsChanged)
    Q_PROPERTY(QObject* markdownMentionAccount READ markdownMentionAccount NOTIFY accountChanged)
    Q_PROPERTY(QObject* attachmentService READ attachmentService NOTIFY accountChanged)
public:
    QObject* bookmarks() { return &_bookmarks; }
    explicit MobileController(AccountManager& manager);
    ~MobileController() override;
    QAbstractItemModel* workspace() const;
    QString activeViewId() const;
    void restoreWorkspaceSelection(bool preferSavedAccount = true);
    void cancelSidebarRestore();
    void saveViewportBookmark();
    void setApplicationActive(bool active);
    void checkpointForSuspend();
    bool notificationDestinationVisible(const Backend& session, const QString& channel, const QString& root) const;
    void receiveNotification(const QString& title, const QString& body, const NotificationTarget& target);
    void clearSessionNotification(const QObject& session);
    void openNotificationTarget(const NotificationTarget& target);
    QVariantMap notification() const { return _notification; }
    Q_INVOKABLE void setNotificationViewVisible(bool visible) { _notificationViewVisible = visible; }
    Q_INVOKABLE void dismissNotification(const QString& token);
    Q_INVOKABLE void activateNotification(const QString& token);
    Q_INVOKABLE void cancelViewportRestore();
    bool hasAccounts() const;
    QAbstractItemModel* timeline() { return &activeTimeline(); }
    QAbstractItemModel* channelTimeline() { return &_channelTimeline; }
    QAbstractItemModel* threadTimeline() { return &_threadTimeline; }
    QAbstractItemModel* sidebar() { return &_sidebarProxy; }
    QString sidebarTeamTitle() const;
    QString sidebarTeamIdentity() const;
    QModelIndex sidebarTeamRootIndex() const;
    int sidebarTeamCount() const;
    int sidebarTeamPosition() const;
    Q_INVOKABLE bool switchSidebarTeam(bool forward);
    Q_INVOKABLE QVariantList sidebarTeamChoices() const;
    Q_INVOKABLE bool selectSidebarTeam(const QString& account, const QString& team);
    Q_INVOKABLE QVariantMap sidebarTeamTarget() const;
    QAbstractItemModel* collection() { return &_collection; }
    QAbstractItemModel* directory() { return &_directory; }
    Q_INVOKABLE QVariantList directoryTeams() const;
    Q_INVOKABLE void requestJoinableTeams(const QString& account, const QString& request);
    Q_INVOKABLE void joinSelectedTeam(const QString& account, const QString& team, const QString& request);
    Q_INVOKABLE void openPublicDirectory(const QString& account, const QString& team);
    Q_INVOKABLE bool openChannelCreation(const QString& account, const QString& team);
    Q_INVOKABLE void openMemberDirectory();
    Q_INVOKABLE bool openSidebarMembers(const QString& account, const QString& team, const QString& channel);
    Q_INVOKABLE bool searchSidebarConversation(const QString& account, const QString& team, const QString& channel);
    QObject* userPicker() { return &_userPicker; }
    QObject* userGroups() { return &_userGroups; }
    Q_INVOKABLE void openUserGroups(const QString& account);
    Q_INVOKABLE QVariantList pickerAccounts() const;
    Q_INVOKABLE void openConversationPicker(const QString& account);
    Q_INVOKABLE void openInvitePicker();
    QAbstractItemModel* queue() { return &_queueProxy; }
    int queueMode() const { return _queueMode; }
    QVariantMap pendingQueueEntry() const;
    uint unreadQueueCount() const { return _unreadQueueCount; }
    bool activityMarkReadBusy() const { return _queueSources.markingRead(); }
    Q_INVOKABLE void markActivityRead();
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
    bool personalConversation() const;
    bool channelMuted() const;
    bool canCopyChannelReference() const;
    Q_INVOKABLE void toggleChannelMuted();
    Q_INVOKABLE void copyChannelReference();
    Q_INVOKABLE void copyChannelLink();
    Q_INVOKABLE void searchConversation();
    Q_INVOKABLE QVariantMap conversationMenuState() const;
    Q_INVOKABLE QVariantMap channelDetails() const;
    Q_INVOKABLE void requestChannelPropertiesPermission(const QString& account, const QString& team,
                                                       const QString& channel, const QString& request);
    Q_INVOKABLE void saveChannelProperties(const QString& account, const QString& team, const QString& channel,
        const QString& request, const QVariantMap& original, const QVariantMap& edited);
    Q_INVOKABLE void setChannelFavorite(const QString& context, const QString& request, bool favorite);
    Q_INVOKABLE void leaveCurrentChannel(const QString& context, const QString& request);
    Q_INVOKABLE void requestConversionTeams(const QString& context, const QString& request);
    Q_INVOKABLE void convertCurrentGroup(const QString& context, const QString& request,
        const QString& team, const QString& name, const QString& display);
    QObject* postThreadFollow() { return &_postThreadFollow; }
    Q_INVOKABLE void preparePostThreadFollow(const QString& key, const QString& context);
    Q_INVOKABLE bool togglePostThreadFollow(const QString& key, const QString& context);
    Q_INVOKABLE void closePostThreadFollow();
    bool threadFollowing() const { return _threadFollow.following(); }
    bool canToggleThreadFollowing() const;
    Q_INVOKABLE void toggleThreadFollowing();
    Q_INVOKABLE bool requiresLogin(const QString& id) const;
    Q_INVOKABLE QVariantMap beginLogin(const QString& id);
    QString loginHint() const;
    QStringList ssoProviders() const;
    bool ssoPending() const { return _sso != nullptr; }
    bool awaitingSsoReturn() const;
    Q_INVOKABLE void requestSignInOptions(const QString& server);
    Q_INVOKABLE void startSso(int index, const QString& mirrors, const QString& alias);
    Q_INVOKABLE void pasteSsoReturn();
    Q_INVOKABLE void cancelSso();
    Q_INVOKABLE void requestLoginHint(const QString& server);
    Q_INVOKABLE void clearLoginHint();
    QString status() const { return _status; }
    QString statusDetails() const { return _statusDetails; }
    QString conversationNotice() const { return _conversationNotice; }
    quint64 postActionRevision() const { return _postActionRevision; }
    Q_INVOKABLE bool postActionPending(const QString& key, quint64 revision) const;
    Q_INVOKABLE QVariantMap pollDefinition(const QString& key, const QString& context) const;
    bool busy() const { return _busy; }
    bool callsSupported() const;
    Q_INVOKABLE void checkCallsSupport();
    bool canSend() const;
    bool scheduledPostsAvailable() const;
    int scheduledCount() const;
    Q_INVOKABLE void openConversationScheduled();
    Q_INVOKABLE bool editScheduledMessage(const QString& id);
    Q_INVOKABLE bool cancelScheduledEdit();
    Q_INVOKABLE bool cancelPostEdit();
    Q_INVOKABLE bool sendScheduledNow(const QString& message, const QString& context);
    bool scheduling() const;
    Q_INVOKABLE bool scheduleMessage(const QString& message, const QString& context, const QString& choice);
    bool ktalkAvailable() const;
    Q_INVOKABLE bool startKTalk(const QString& context, bool callEveryone);
    Q_INVOKABLE void openKTalkMeeting(const QUrl& url);
    QVariantMap composerDraft() const;
    QVariantMap composerPriority() const;
    Q_INVOKABLE bool setComposerPriority(const QString& context, const QString& priority,
                                         bool requestedAck, bool persistentNotifications);
    bool importingFiles() const { return _importThread != nullptr; }
    Q_INVOKABLE bool addDraftFiles(const QList<QUrl>& urls, const QString& context);
    Q_INVOKABLE bool attachOversizedPaste(const QString& existing, const QString& selected,
                                         const QString& pasted, const QString& context);
    Q_INVOKABLE void removeDraftFile(int index, const QString& path, const QString& context);
    Q_INVOKABLE QUrl draftImageSource(int index, const QString& path, const QString& context) const;
    Q_INVOKABLE QVariantMap makeInlineAttachment(const QString& text, int start, int end,
        int index, const QString& path, const QString& context) const;
    Q_INVOKABLE void clearDraftQuote(const QString& context);
    Q_INVOKABLE void finishRecoveredDraft(const QString& context);
    quint64 avatarRevision() const { return _avatarRevision; }
    UserProfileModel* profileModel() { return &_profileModel; }
    Q_INVOKABLE QString ownProfileId() const;
    Q_INVOKABLE bool openUserProfile(const QString& account, const QString& user);
    Q_INVOKABLE bool copyProfileUsername(const QString& account, const QString& user);
    quint64 mentionRevision() const { return _mentionRevision; }
    Q_INVOKABLE QVariantMap mentionGroups(const QString& channel, quint64 revision) const;
    Q_INVOKABLE QString mentionTeamName(const QString& channel) const;
    Q_INVOKABLE void openMentionLink(const QString& channel, const QString& link);
    quint64 emojiRevision() const { return _emojiRevision; }
    QObject* markdownEmojiRegistry() const;
    QObject* markdownMentionAccount() const;
    Q_INVOKABLE int defaultEmojiSkinTone() const;
    Q_INVOKABLE int defaultEmojiGender() const;
    Q_INVOKABLE QVariantMap emojiPresentation(const QString& name, quint64 revision);
    Q_INVOKABLE QVariantMap accountEmojiPresentation(const QString& account, const QString& name, quint64 revision);
    Q_INVOKABLE QVariantList rankedReactions(quint64 revision);
    Q_INVOKABLE QVariantList emojiChoices(const QString& search, int category, int skinTone, quint64 revision, int gender = -1);
    Q_INVOKABLE void requestEmojiCatalog(const QString& search, int category);
    Q_INVOKABLE bool toggleReaction(const QString& key, const QString& name);
    Q_INVOKABLE QVariantMap beginForward(const QString& key, const QString& context);
    Q_INVOKABLE bool submitForward(const QString& context, const QString& target,
                                   const QString& comment, bool permalink);
    Q_INVOKABLE QStringList personSearchTerms(const QString& term) const;
    Q_INVOKABLE void searchForwardUsers(const QString& context, const QString& term);
    Q_INVOKABLE void abandonForward(const QString& context);
    QObject* attachmentService() const;
    Q_INVOKABLE QUrl avatarSource(const QString& userId, const QString& digest, quint64 revision);
    Q_INVOKABLE QUrl accountAvatarSource(const QString& account, const QString& userId, quint64 revision);
    Q_INVOKABLE void login(const QString& server, const QString& user, const QString& secret,
                           bool personalAccessToken, const QString& mirrors, const QString& alias, bool saveOnly);
    Q_INVOKABLE void openWorkspace(const QString& viewId, const QString& accountId);
    Q_INVOKABLE void toggleServerConnection(const QString& viewId, const QString& accountId);
    Q_INVOKABLE QVariantMap beginWorkspaceEdit();
    Q_INVOKABLE QVariantMap workspaceEditSnapshot() const;
    Q_INVOKABLE QString editWorkspace(const QString& action, const QString& id,
                                      const QString& value, int number);
    Q_INVOKABLE QString saveWorkspaceEdit();
    Q_INVOKABLE void cancelWorkspaceEdit();
    Q_INVOKABLE QVariantMap serverDetails(const QString& accountId) const;
    Q_INVOKABLE QVariantMap beginServerEdit(const QString& accountId);
    Q_INVOKABLE void saveServerEdit(const QString& alias, const QString& server,
                                    const QString& login, const QString& secret, bool tokenMode,
                                    const QString& mirrors);
    Q_INVOKABLE void removeServerEdit();
    Q_INVOKABLE void cancelServerEdit();
    bool serverEditBusy() const { return _serverEditBusy; }
    bool serverCredentialsEditable() const;
    void openChannel(const QString& id);
    Q_INVOKABLE void openThread(const QString& rootId);
    Q_INVOKABLE void openThreadRootInChannel();
    Q_INVOKABLE void requestReactionDetails(const QString& key, const QString& name);
    Q_INVOKABLE void openCollection(int mode);
    Q_INVOKABLE void openHashtagSearch(const QString& link);
    Q_INVOKABLE void openPinnedPosts();
    Q_INVOKABLE bool removePinnedEntry(const QString& key);
    Q_INVOKABLE void activateCollectionEntry(const QString& key);
    Q_INVOKABLE bool removeSavedEntry(const QString& key);
    Q_INVOKABLE void activateSidebar(const QModelIndex& index);
    Q_INVOKABLE void setConversationSearch(const QString& term);
    Q_INVOKABLE void setCategoryCollapsed(const QModelIndex& index, bool collapsed);
    Q_INVOKABLE QVariantMap sidebarCategoryTarget(const QModelIndex& index) const;
    Q_INVOKABLE QVariantMap sidebarConversationState(const QString& account, const QString& team,
                                                   const QString& channel) const;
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
    Q_INVOKABLE QString historySwipeTitle(bool forward) const;
    Q_INVOKABLE QString sidebarTeamSwipeTitle(bool forward) const;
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
    Q_INVOKABLE QVariantMap composerClassicSmiley(const QString& text, int cursor,
                                                  const QString& context) const;
    Q_INVOKABLE QVariantMap composerClassicLoad(const QString& markdown) const;
    Q_INVOKABLE QString composerClassicWireText(const QString& text,
                                               const QVariantList& marks) const;
    Q_INVOKABLE QVariantMap formatComposer(const QString& text, int start, int end,
                                          const QString& command, const QString& context) const;
    Q_INVOKABLE void saveDraft(const QString& message, const QString& context);
    Q_INVOKABLE bool send(const QString& message, const QString& context);
    Q_INVOKABLE void retryPost(const QString& key);
    Q_INVOKABLE void openPostReference(const QString& key, const QString& target);
    Q_INVOKABLE QVariantMap postActionDetails(const QString& key) const;
    Q_INVOKABLE QString selectionQuote(const QString& key, const QString& context, const QString& selection) const;
    Q_INVOKABLE QVariantMap insertSelectionQuote(const QString& text, int cursor,
                                                 const QString& quote, const QString& context) const;
    QStringList selectedPostIds() const;
    bool selectedPostsDeletable() const;
    Q_INVOKABLE void setPostsSelected(const QStringList& keys, bool selected);
    Q_INVOKABLE void clearPostSelection();
    Q_INVOKABLE bool copySelectedPosts();
    Q_INVOKABLE bool deleteSelectedPosts(const QStringList& expected);
    Q_INVOKABLE bool performPostAction(const QString& key, const QString& context,
                                       const QString& action, const QString& value = {});
    Q_INVOKABLE void invokeStructuredAction(const QString& key, const QString& action);
    Q_INVOKABLE void requestPoll(const QString& key, const QString& context, const QString& request);
    Q_INVOKABLE void votePoll(const QString& key, const QString& context, const QString& request, const QString& action);
    Q_INVOKABLE void createPoll(const QString& context, const QString& request, const QString& question,
        const QStringList& options, bool anonymous, bool anonymousCreator, bool progress,
        bool allowAdd, int maxVotes);
    InteractiveDialogModel* interactiveDialog() { return &_interactiveDialog; }
    Q_INVOKABLE void publishTyping();
    QString typingText() const;

signals:
    void loginHintChanged();
    void ssoChanged();
    void ssoSuggested();
    void serverEditChanged();
    void serverEditFinished(bool success, const QString& error, const QString& details);
    void reactionDetailsReady(const QString& key, const QString& name, const QStringList& readers, bool initial);
    void scopedSearchInputRequested();
    void accountsChanged();
    void activeViewChanged();
    void callsSupportedChanged();
    void accountChanged();
    void ktalkChanged();
    void channelChanged();
    void historyChanged();
    void channelsChanged();
    void sidebarTeamChanged();
    void statusChanged();
    void conversationNoticeChanged();
    void postActionsChanged();
    void postSelectionChanged();
    void pollDefinitionChanged();
    void pollActionFinished(const QString& key, const QString& context, const QString& request,
                            bool success, bool management, const QString& error);
    void notificationChanged();
    void loginSucceeded();
    void configurationSaved();
    void draftChanged();
    void schedulingChanged();
    void scheduledCountChanged();
    void composerPriorityChanged();
    void composerCompletionsChanged();
    void importingFilesChanged();
    void voiceChanged();
    void avatarsChanged();
    void pollCreationFinished(const QString& context, const QString& request, bool success, const QString& error);
    void pollDetailsReceived(const QString& key, const QString& context, const QString& request,
                             const QVariantMap& details, const QString& error);
    void joinableTeamsReceived(const QString& request, const QVariantList& rows, const QString& error);
    void teamJoinFinished(const QString& request, bool success, const QString& error);
    void sidebarCategoryActionFinished(const QString& request, bool success, const QString& error);
    void emojisChanged();
    void accountEmojiChanged(const QString& account, const QString& name);
    void mentionsChanged();
    void mentionProfileChanged(const QString& username);
    void mentionProfileRequested(const QString& account, const QString& user);
    void mentionGroupRequested();
    void typingChanged();
    void queueChanged();
    void pendingQueueEntryChanged();
    void queueCountsChanged();
    void threadFollowChanged();
    void channelActionFinished(const QString& context, const QString& request, bool success, const QString& error);
    void channelPropertiesPermissionReceived(const QString& account, const QString& channel,
                                             const QString& request, bool allowed);
    void channelPropertiesFinished(const QString& account, const QString& channel, const QString& request,
                                   bool success, const QString& error);
    void conversionTeamsReceived(const QString& context, const QString& request,
                                const QVariantList& rows, const QString& error);
    void forwardFinished(const QString& context, bool success, const QString& error);
    void forwardUsersFound(const QString& context, const QString& term, const QVariantList& rows);

private:
    Q_SLOT void handleSsoReturn(const QUrl& url);
    void probeLogin(QString address, bool offerSso);
    BrowserSso* _sso = nullptr;
    QUrl _ssoServer;
    QStringList _ssoRoutes;
    LoginHintProbe* _loginHintProbe = nullptr;
    QString _loginHint;
    QString _loginAccountId;
    void setStatus(const QString& status, bool busy = false, const QString& details = {});
    void clearNotification();
    void bindAccount(Account* account);
    void selectAccount(const QString& id);
    bool conversationRequestCurrent(const Backend* session, const QString& context) const;
    bool sidebarRequestCurrent(const Account* owner, const Backend* session, const QString& view) const;
    void bindServerUi();
    QString serverActionContext() const;
    void setConversationNotice(const QString& message);
    void clearConversationNotice();
    void clearPostActions();
    void dispatchPostAction(const BackendPost& post, const QString& action,
                            std::function<void(bool, const QString&)> finished);
    enum class EntryPosition { NewVisit, ChannelList, History };
    void openConversation(const QString& channelId, const QString& rootId,
                          EntryPosition position = EntryPosition::NewVisit);
    void openCollectionWithTerms(int mode, const QString& terms, const QString& teamId = {});
    void closeCollection();
    ViewNavigationSession* historySession() const;
    ViewNavigationSession::Location currentHistoryLocation() const;
    void recordHistoryLocation();
    void saveHistoryLocation();
    bool historyStep(bool forward);
    bool historyLocationAvailable(const ViewNavigationSession::Location& location) const;
    bool historyLocationGone(const ViewNavigationSession::Location& location) const;
    QString groupMentionTeam(const BackendChannel& channel) const;
    static QString conversationTitle(const BackendChannel& channel, const QString& rootId);
    bool presentHistoryLocation(const ViewNavigationSession::Location& location);
    bool _replayingHistory = false;
    void scheduleQueueRefresh();
    void refreshQueue();
    void clearPendingNavigation();
    void cancelPendingNavigation();
    void closeChannel(bool flush = true, bool retainParent = false);
    TimelineModel& activeTimeline() { return _rootId.isEmpty() ? _channelTimeline : _threadTimeline; }
    const TimelineModel& activeTimeline() const { return _rootId.isEmpty() ? _channelTimeline : _threadTimeline; }
    void refreshTimelineContent();
    void scheduleAvatarRefresh();
    enum class ChannelRefresh { None, Directs, Catalog };
    void scheduleChannels(ChannelRefresh scope = ChannelRefresh::Catalog);
    void refreshMergedDirects();
    void refreshChannels();
    QString favoriteTeamContext() const;
    void bindThreadFollow();
    void restoreViewportBookmark(const NavigationTabsModel::ViewportAnchor& anchor);
    bool restoreChannelContext(NavigationTabsModel::ViewportAnchor anchor,
                               const QStringList& ids, bool oldest, bool newest);
    void clearSidebar();
    void syncVisibleAccounts();
    QList<MobileSidebarProxy::TeamKey> sidebarTeamKeys() const;
    QString sidebarTeamTitleForKey(const MobileSidebarProxy::TeamKey& key) const;
    int adjacentSidebarTeamIndex(const QList<MobileSidebarProxy::TeamKey>& keys, bool forward) const;
    void synchronizeSidebarTeam();
    bool bindVisibleAccount(const QString& id);
    const BackendPost* actionablePost(const QString& key) const;
    QString postActionContext() const;
    QString composerContext() const;
    void resetComposerPriority();
    bool submitScheduledEdit(const QString& message, const QString& context, qint64 when, bool now);
    void resetComposerInteraction();
    bool updateComposerDraft(const DraftEntry& entry);
    DraftEntry composerEntry() const;
    bool beginPostEdit(const BackendPost& post);
    bool submitPostEdit(const QString& message, const QString& context);
    void clearPostEdit();
    bool editTargetUnchanged() const;
    bool validateComposerLength(const QString& message, const QString& replyTo = {});
    void refreshComposerQuote();
    void activateRecoveredDraft(const QString& key);
    void cancelVoice();
    void startVoiceGranted(const QString& context);
    AccountManager& _manager;
    std::optional<WorkspaceLayout> _workspaceEdit;
    QPointer<Account> _serverEditAccount;
    QMetaObject::Connection _serverEditStateConnection;
    quint64 _serverEditGeneration = 0;
    bool _serverEditBusy = false;
    bool _serverEditOwnsAttempt = false;
    SidebarTreeModel _sidebarModel;
    MobileSidebarProxy _sidebarProxy;
    QTimer _initialTeamWait;
    MobileSidebarProxy::TeamKey _pendingSidebarTeam;
    bool _keepSidebarFallback = false;
    QPersistentModelIndex _announcedTeamRoot;
    QString _announcedTeamTitle;
    int _announcedTeamCount = 0;
    int _announcedTeamPosition = 0;
    SidebarChannelSources _sidebar;
    QStringList _visibleAccountIds;
    SidebarTreeNode* _sharedConversations = nullptr;
    QString _conversationSearch;
    // Only the current channel and its current thread can coexist. The
    // controller owns both view-source chains, not the account or history.
    TimelineModel _channelTimeline;
    TimelineModel _threadTimeline;
    PostCollectionModel _collection;
    MobileDirectoryModel _directory;
    MobileUserPicker _userPicker;
    UserGroupsModel _userGroups;
    SidebarTreeModel _queueModel;
    QSortFilterProxyModel _queueProxy;
    SidebarQueueSources _queueSources;
    UnreadViewFilters _unreadFilters;
    int _queueMode = 0;
    uint _unreadQueueCount = 0;
    bool _queueRefreshScheduled = false;
    struct NavigationTarget {
        enum Kind { None, Post, Draft, Queue, Link };
        Kind kind = None;
        QString id;
        QString recoveredKey;
        QString threadId = {};
        EntryPosition position = EntryPosition::NewVisit;
    } _pendingNavigation;
    QPointer<Backend> _serverUiSession;
    quint64 _serverActionEpoch = 0;
    quint64 _postActionRevision = 0;
    QSet<QString> _pendingPostActions;
    std::map<QString, PostResidencyLease> _selectedPosts;
    QString _conversationNotice;
    QTimer _conversationNoticeTimer;
    QMetaObject::Connection _serverDialogConnection;
    QMetaObject::Connection _ktalkAvailabilityConnection;
    QMetaObject::Connection _callsSupportConnection;
    QMetaObject::Connection _scheduledAvailabilityConnection;
    QMetaObject::Connection _scheduledSummaryConnection;
    QMetaObject::Connection _receiptRecoveryConnection;
    QMetaObject::Connection _schedulingDraftConnection;
    QString _schedulingContext;
    QJsonObject _scheduledEdit;
    QString _scheduledEditText;
    QMetaObject::Connection _mentionGroupsConnection;
    QMetaObject::Connection _mentionProfilesConnection;
    InteractiveDialogModel _interactiveDialog;
    ChannelBookmarks _bookmarks;
    QPointer<Account> _account;
    QPointer<BackendChannel> _channel;
    QObject* _accountContext = nullptr;
    QObject* _channelContext = nullptr;
    QString _channelViewId;
    QString _rootId;
    ThreadFollowModel _threadFollow;
    ThreadFollowModel _postThreadFollow;
    QString _postThreadFollowKey;
    QString _composerTeamContext;
    ComposerAutocomplete* _autocomplete = nullptr;
    ComposerDraftSession _draftSession;
    QString _editPostId;
    QString _editOriginalMessage;
    QList<QString> _editOriginalFiles;
    DraftEntry _editDraft;
    PostResidencyLease _editLease;
    QHash<QString, QString> _editUploadIds;
    QPointer<Backend> _editUploadSession;
    ComposerQuoteModel _quoteModel;
    quint64 _composerRevision = 0;
    PostPriority _composerPriority;
    QThread* _importThread = nullptr;
    VoiceMessageRecorder* _voice = nullptr;
    QString _voiceContext;
    qint64 _voiceElapsed = 0;
    bool _voicePermissionPending = false;
    quint64 _voicePermissionGeneration = 0;
    TimelineReadBinding _reads;
    quint64 _restoreGeneration = 0;
    quint64 _navigationGeneration = 0;
    quint64 _avatarRevision = 0;
    bool _avatarRefreshScheduled = false;
    UserProfileModel _profileModel;
    quint64 _emojiRevision = 0;
    quint64 _mentionRevision = 0;
    std::optional<PostCreateService::ForwardSource> _forwardSource;
    QPointer<Backend> _forwardSession;
    QString _forwardContext;
    quint64 _forwardGeneration = 0;
    quint64 _forwardSearchGeneration = 0;
    QSet<QString> _forwardUserIds;
    bool _forwardSubmitting = false;
    bool _creatingPersonal = false;
    QString _status;
    QString _statusDetails;
    bool _busy = false;
    ChannelRefresh _pendingChannelRefresh = ChannelRefresh::None;
    bool _applicationActive = false;
    bool _notificationViewVisible = false;
    QVariantMap _notification;
    NotificationTarget _notificationTarget;
    QTimer _notificationTimer;
    quint64 _notificationSerial = 0;
};

} // namespace Mattermost
