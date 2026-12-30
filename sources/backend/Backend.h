/**
 * @file Backend.h
 * @brief
 * @author Lyubomir Filipov
 * @date Dec 11, 2021
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <functional>
#include <memory>

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkCookie>
#include <QObject>
#include <QPointer>
#include <QList>
#include <QSet>
#include <QAtomicInteger>
#include <QTimer>
#include <QStringList>

#include "backend/types/BackendLoginData.h"
#include "backend/LoginResponsePolicy.h"
#include "backend/HTTPConnector.h"
#include "backend/NetworkSessionContext.h"
#include "backend/ExternalImagePolicy.h"
#include "backend/WebSocketConnector.h"
#include "backend/WebSocketEventHandler.h"
#include "backend/Storage.h"
#include "backend/ServerDialogsMap.h"
#include "backend/RequestTracker.h"

class QJsonObject;

namespace Mattermost {

struct BackendNewPollData;

class AttachmentUploadService;
class PostCreateService;
class ReadReceiptService;
class UserPreferencesSync;

class Backend: public QObject
{
    Q_OBJECT
public:
	explicit Backend (QObject *parent = nullptr);
    // The composing owner supplies retained Storage; Backend has
    // no dependency on the type or lifetime policy of that owner.
    using IdentityCheck = std::function<LoginFailure(const QString&, const QString&)>;
    Backend(QObject* parent, std::shared_ptr<Storage> sharedStorage, IdentityCheck checkIdentity);
    // End the session while preserving the externally supplied data store.
    void suspendSession();
    // Terminal shutdown: the object may await deleteLater but cannot start work.
    void retire();
    ~Backend() override;

	bool autoLoginEnabled ();
    bool lastLoginFailureTransient() const { return _lastLoginFailureTransient; }
    const LoginFailure& lastLoginFailure() const { return _lastLoginFailure; }
    bool canCreatePersonalAccessToken() const;
    enum class TokenResult { Created, Denied, InvalidDescription, Failed };
    using TokenCallback = std::function<void(TokenResult, const QString&)>;
    void createPersonalAccessToken(const QString& description, TokenCallback callback);

    bool bookmarksUnsupported() const { return _bookmarksUnsupported; }
    void markBookmarksUnsupported() { _bookmarksUnsupported = true; }
    bool loggedIn() const { return isLoggedIn; }
    // Start the authenticated account's data projections once, independently
    // of whether a window or View has been attached.
    void startAccountData();
    bool accountDataStarted() const { return _accountDataStarted; }
    bool accountCatalogReady() const { return _accountCatalogReady; }

	void reset ();

	//login to server (/users/login)
	void login (const BackendLoginData& loginData, std::function<void(const QString&)> callback);
    // Retry transient failures of a previously saved session token. Explicit
    // credential submission uses the one-shot login API above.
    void restoreLogin(const BackendLoginData& credentials,
                      std::function<void(const QString&)> callback);

    // Cancel an unfinished startup login without affecting stored credentials.
    void cancelPendingLogin();

    // Stop old-session realtime and HTTP work while UI objects are still
    // alive; the owner then destroys them before logout() resets Storage.
    void prepareForLogout();

	//logout (/users/logout)
	void logout (std::function<void ()> callback);

	//get specific user (/users/userID)
	void retrieveUser (const QString& userID, std::function<void(const BackendUser&)> callback);

	//get user's preferences (/users/{user_id}/preferences)
	void retrieveUserPreferences ();
    UserPreferencesSync& preferences() { return *_preferences; }
    bool isPostFlagged(const QString& postId) const { return _flaggedPostIds.contains(postId); }
    void setPostSaved(const QString& postId, bool saved);
    void setPostSavedChecked(const QString& postId, bool saved, std::function<void(bool)> done);

    using PreferenceWriteResult = std::function<void(bool)>;
    void updateUserPreferences(const BackendUserPreferences& preferences, PreferenceWriteResult callback = {});
    void deleteUserPreferences(const BackendUserPreferences& preferences, PreferenceWriteResult callback = {});

    using StatusUpdateResult = std::function<void(bool success, const QString& error)>;
    // Attach a mobile push address to this authenticated session, not the account catalog.
    void attachPushDevice(const QString& deviceId, StatusUpdateResult callback);
    void setOwnAvailability(const QString& status, StatusUpdateResult callback);
    void setOwnCustomStatus(const QString& emoji, const QString& text,
                            const QString& duration, const QString& expiresAt,
                            StatusUpdateResult callback);
    void clearOwnCustomStatus(StatusUpdateResult callback);
    using RecentCustomStatusesCallback =
        std::function<void(QVector<BackendUserCustomStatus>)>;
    void retrieveRecentCustomStatuses(RecentCustomStatusesCallback callback);
    void removeRecentCustomStatus(const BackendUserCustomStatus& status,
                                  StatusUpdateResult callback);
    // Automatic presence heartbeats use the official WS user_update_active_status.
    // Never change manually selected Away/DND/Offline via the REST status API.
    void reportUserActivity(bool active);

	//get user's status (/users/status/ids)
	void retrieveMultipleUsersStatus (const QVector<QString>& userIDs, std::function<void()> callback);

	//get count of all users in the system (users/stats)
	void retrieveTotalUsersCount (std::function<void(uint32_t)> callback);

	//get all users (/users?per_page=200&page=pageIdx);
	void retrieveAllUsers ();

	//get own teams (/users/me/teams)
	void retrieveOwnTeams (std::function<void(BackendTeam&)> callback);

	//get all public teams on the server (/teams)
	void retrieveAllPublicTeams ();

    // Retrieve public teams suitable for the sidebar's "Add team" action.
    void retrieveJoinableTeams(std::function<void(QJsonArray)> callback,
                               std::function<void()> failed = {});

    // Join an existing server team as the logged-in user.
    void joinTeam(const QString& teamId, StatusUpdateResult callback = {});

	//get a team (/teams/teamID)
	void retrieveTeam (QString teamID);

	//get one page of public channels for a team (/teams/{team_id}/channels)
	void retrieveTeamPublicChannelsPage(QString teamID, int page, int perPage,
	                                    std::function<void(QJsonArray)> callback,
                                        std::function<void()> failed = {});
	//search channels in a team without preloading the public channel directory
	void searchTeamPublicChannels(QString teamID, QString term,
	                              std::function<void(QJsonArray)> callback,
                                  std::function<void()> failed = {});

    // Get member counts for multiple channels in one request
    // (/channels/stats/member_count), matching Mattermost's Browse Channels UI.
    void retrieveChannelsMemberCounts(const QStringList& channelIds,
                                      std::function<void(QJsonObject)> callback);

    // The account-wide catalog includes team channels and canonical DM/GM.
    void retrieveOwnChannelMemberships();
    // Fetch the authenticated user's per-channel member/read metadata.
    // Consumers own interpretation; a partial page never escapes.
    void fetchChannelMemberships(std::function<void(bool, const QJsonArray&)> callback);

	//get multiple team members (/teams/{teamID}/members)
	void retrieveTeamMembers (BackendTeam& team, int page = 0);

	//get a single team member (/teams/teamID/members/{userID})
	void retrieveTeamMember (BackendTeam& team, const BackendUser& user);

	//get a channel (/channels/channelID)
	void retrieveChannel (BackendTeam& team, QString channelID,
	                     std::function<void(BackendChannel&)> callback = {},
                             bool membershipKnown = true, std::function<void()> failure = {});
    void ensureChannelMembership(BackendChannel& channel, std::function<void(bool)> callback);
	void retrieveDirectChannel (QString channelID);

	//get posts in a channel (/channels/{channel_id}/posts)
	void retrieveChannelPosts (BackendChannel& channel, int page, int perPage);

	//get channel's pinned posts (/channels/{channel_id}/pinned)
	void retrieveChannelPinnedPosts (BackendChannel& channel, std::function<void(bool)> completed = {});

	//get older posts in a channel (before the first one) (/channels/ID/posts)
	void retrieveChannelOlderPosts (BackendChannel& channel, int perPage);

	//get first unread post in a channel (/users/{user_id}/channels/{channel_id}/posts/unread)
    void retrieveChannelUnreadPost(BackendChannel& channel,
                                   std::function<void(const QString&, const QJsonObject&)> responseHandler,
                                   bool rootsOnly = false,
                                   std::function<QHash<QString, quint64>()> readRoots = {});

	//get a single channel member (/channels/{channel_id}/members/{user_id})
	void retrieveChannelMember (BackendChannel& channel, const BackendUser& user);

	//get poll metadata (/plugins/com.github.matterpoll.matterpoll/api/v1/polls/{poll_id}/metadata)
	void retrievePollMetadata (BackendPoll& poll, StatusUpdateResult callback = {});

	//mark the channel as viewed (/channels/members/me/view), so that the server knows that the channel is viewed
	void markChannelAsViewed (BackendChannel& channel);

	//edit channel properties (PUT /channels/{channel_id})
    void editChannelProperties(BackendChannel& channel, const BackendChannelProperties& newProperties,
                               StatusUpdateResult callback = {});

    // Edit only the Markdown channel topic. The server decides whether the
    // user has manage_*_channel_properties permission (or DM/GM membership).
    // On success, update the canonical channel and emit onUpdated.
    void editChannelHeader(BackendChannel& channel, const QString& header,
                           StatusUpdateResult callback);

	//add new post in a channel (/posts)
	void addPost (BackendChannel& channel, const QString& message, const QList<QString>& attachments, const QString& rootID = "");
	void addPost (BackendChannel& channel, const QString& message, const QList<QString>& attachments,
	              const QString& rootID, const QJsonObject& props);

	//edit post (/posts/{post_id}/patch)
	void editPost (const QString& postID, const QString& message, const QList<QString>& attachments);

	//delete a post (/posts/{post_id})
	void deletePost (const QString postID);
    void deletePostChecked (const QString postID, std::function<void(bool)> done);

	// pin/unpin a post (/posts/{post_id}/pin, /posts/{post_id}/unpin)
	void pinPost(const QString& postID, const QString& channelID);
	void unpinPost(const QString& postID, const QString& channelID);
    void setPostPinned(const QString& postId, const QString& channelId, bool pinned);
    bool pinChangePending(const QString& postId) const { return _pendingPins.contains(postId); }
    void setPostPinnedChecked(const QString& postId, const QString& channelId, bool pinned, std::function<void(bool)> done);

	//add a poll (/actions/dialogs/submit /plugins/com.github.matterpoll.matterpoll/api/v1/polls/create)
	void addPoll (BackendChannel& channel, const BackendNewPollData& pollData);

	//add/remove the logged-in user's reaction
	void addPostReaction(const QString& postID, const QString& emojiName);
    void addPostReactionChecked(const QString& postID, const QString& emojiName, std::function<void(bool)> done);
	void removePostReaction(const QString& postID, const QString& emojiName);
    void removePostReactionChecked(const QString& postID, const QString& emojiName, std::function<void(bool)> done);
    // Pickers ensure a reaction exists; clicking a reaction chip toggles it.
    enum class ReactionAction { EnsureAdded, Toggle };
    void reactToPost(const BackendPost& post, const QString& emojiName, ReactionAction action);
    void reactToPostChecked(const BackendPost& post, const QString& emojiName, ReactionAction action, std::function<void(bool)> done);

	//send a post action (/posts/{post_id}/actions/{action})
	void sendPostAction (const BackendPost& post, const QString& action, const QString& teamContextId = {},
                         StatusUpdateResult callback = {}, const QString& requestContext = {});

    enum class UploadTarget { Post, Bookmark };
	void uploadFile(
	    BackendChannel& channel,
	    const QString& filePath,
	    std::function<void(QString, QString)> responseHandler,
	    HTTPConnector::UploadProgressHandler progressHandler = {},
        UploadTarget target = UploadTarget::Post, const QByteArray& contents = {});

	//create a team channel (/channels)
	void createChannel(BackendTeam& team,
	                   const QString& name,
	                   const QString& displayName,
	                   const QString& purpose,
	                   bool privateChannel,
	                   std::function<void(BackendChannel&)> callback = {},
                           std::function<void(const QString&)> failure = {},
                           const QString& topic = {});

	//create a direct channel with given user (/channels/direct)
	void createDirectChannel(const BackendUser& user,
	                         std::function<void(BackendChannel&)> callback = {});
    // Report failures as well as success for flows (e.g. forwarding) that
    // must leave the dialog actionable after a rejected channel creation.
    void createDirectChannelDetailed(
        const BackendUser& user,
        std::function<void(BackendChannel*, const QString&)> callback);

	//create/open a group direct channel (/channels/group)
	void createGroupChannel(const QStringList& userIds,
	                        std::function<void(BackendChannel&)> callback = {},
                            std::function<void(const QString&)> failure = {});
    void retrieveGroupConversionTeams(const QString& channelId,
        std::function<void(QJsonArray, const QString&)> callback);
    void convertGroupMessageToChannel(const QString& channelId, const QString& teamId,
        const QString& name, const QString& displayName, StatusUpdateResult callback);
    // Shared reconciliation for local REST results and remote channel_updated.
    BackendChannel* applyConvertedGroupChannel(const QJsonObject& channelData);

    // Resolve effective system/team/channel role permissions from the server.
    enum class PostingPermission { Unknown, Allowed, Denied };
    void checkPostingPermission(BackendChannel& channel, std::function<void(PostingPermission)> callback);
    void canAddChannelMembers(BackendChannel& channel, std::function<void(bool)> callback);
    void canEditChannelProperties(BackendChannel& channel, std::function<void(bool)> callback);
    // Requires manage_channel_roles plus the channel member-management right.
    void canManageChannelRoles(BackendChannel& channel,
                               std::function<void(bool)> callback);
    // Update scheme-admin role, then refresh canonical membership from server.
    void setChannelMemberAdmin(BackendChannel& channel, const QString& userId,
                               bool admin, StatusUpdateResult callback);
    // Report failures and update canonical membership before completing.
    void addChannelMember(BackendChannel& channel, const QString& userId,
                          StatusUpdateResult callback);
    // Sequential validated mutations. The receiver controls submission lifetime;
    // retiring it stops the unsent suffix, not the already submitted request.
    void addChannelMembers(BackendChannel& channel, QStringList userIds,
                           QObject& receiver, std::function<void(const QString&)> added,
                           StatusUpdateResult finished);

	//add a user to a channel (/channels/{channel_id}/members)
	void addUserToChannel (const BackendChannel& channel, const QString& userID,
	                       std::function<void()> callback = {},
                               std::function<void()> failure = {});

	//remove a user from a channel (/channels/{channel_id}/members/{user_id})
	void removeUserFromChannel (const BackendChannel& channel, const QString& userID,
                                StatusUpdateResult completed = {});

	//join a channel (addUserToChannel for loginUser)
	void joinChannel (const BackendChannel& channel,
	                  std::function<void()> callback = {});

	//leave a channel (/channels/{channel_id}/members/{user_id})
	void leaveChannel (const BackendChannel& channel, StatusUpdateResult completed = {});

	//add a user to a team (/teams/{team_id}/members)
	void addUserToTeam (const BackendTeam& team, const QString& userID);

	//remove a user from a team (/teams/{team_id}/members/{user_id})
	void removeUserFromTeam (const BackendTeam& team, const QString& userID,
                             StatusUpdateResult completed = {});

	//send a submit dialog response. In most cases, dialogs are handled by the UI
	void sendSubmitDialog (const QJsonDocument& json, StatusUpdateResult callback = {});

	const BackendUser& getLoginUser () const;

    WebSocketConnector::ConnectionState webSocketConnectionState() const;
    void retryWebSocketConnectionNow();
    void probeWebSocketConnection();
    // Platform connectivity hints are not proof that the server is reachable.
    void onNetworkChanged();
    // Refresh HTTP-backed projections only after the connection controller has
    // verified a lossless Mattermost event replay.
    void reconcileAfterReliableReplay();
    // Recover an authenticated stream whose event backlog is no longer available.
    void reconcileAfterEventGap();

    // Protocol events, independent of presentation or subscription.
    void noteUserTyping(const QString& channelId, const QString& parentId,
                        const QString& userId);
    void noteUserPosted(const QString& channelId, const QString& parentId,
                        const QString& userId);
    void publishUserTyping(const QString& channelId, const QString& parentId,
                           int channelMemberCount);

	Storage& getStorage ();

    // Account-scoped transport. Ordinary services reuse this manager/queue;
    // independently cancellable services own a connector bound to the session.
    HTTPConnector& httpTransport() { return httpConnector; }
    AttachmentUploadService& attachmentUploads();
    PostCreateService& postCreator();
    ReadReceiptService& readReceipts();
    NetworkSessionContext& networkSession() { return _networkSession; }
    const NetworkSessionContext& networkSession() const { return _networkSession; }
    const QString& serverDomain() const { return loginData.domain; }
    void checkCallsSupport();
    bool callsSupported() const { return _callsSupport == CallsSupport::Available; }
    QString callsConnectionId() const { return webSocketConnector.connectionId(); }
    QString serverVersion() const { return webSocketConnector.serverVersion(); }
    ExternalImagePolicy::ProxyMode imageProxyMode() const { return _imageProxyMode; }

    // Authenticated Calls plugin HTTP requests use the existing backend
    // session, cookies, transport, and logout cancellation. No credentials
    // or arbitrary HTTP access are exposed to the native Calls provider.
    using CallsRequestCompletion = std::function<void(int, const QJsonObject&)>;
    bool sendCallsPluginAction(const QString& action, const QJsonObject& data);
    bool sendCallsSdp(const QJsonObject& description);
    void requestCallsPlugin(const QString& method,
                            const QString& relativePath,
                            const QJsonObject& body,
                            QObject* context,
                            CallsRequestCompletion completion);

	ServerDialogsMap& getServerDialogsMap ();

	//retrieve list of users that have any relation with logged in user
	void retrieveKnownUsers(std::function<void()> callback);

    // Decode the websocket payload and publish the protocol event.
    void handleEphemeralMessage(const QJsonObject& data);
signals:
    void pinPendingChanged(const QString& postId);

	/**
	 * Called when unread posts for a channel are received at startup
	 * @param channel
	 */
	void onUnreadPostsAtStartup (const BackendChannel&);

	/**
	 * Called when a channel is being viewed, either from this or from another Mattermost instance
	 * @param channel channel
	 */
	void onChannelViewed (const BackendChannel& channel);
    // Server-originated state changes. Application models decide how to
    // project these into unread queues, drafts and conversation ordering.
    void serverChannelViewed(const BackendChannel& channel, uint64_t viewedAt);
    void serverChannelActivitySnapshot(const QJsonArray& memberships);
    void serverPostUnread(const QString& channelId, const QJsonObject& data);
    // Raw post observations are delivered synchronously and before model updates.
    void serverPostBodyObserved(const QJsonObject& post);
    void serverRootDeleted(const QString& postId);
    void serverPostBodyInvalidated(const QString& postId);
    void serverPostReady(const QString& channelId, const QJsonObject& post);
    void serverPostEdited(const QString& channelId, const QJsonObject& post);
    void serverDraftChanged(const QJsonObject& data, bool deleted);
    void serverThreadStateChanged();
    void serverPostDeleted(const QString& channelId, uint64_t createdAt,
                           const QString& authorId, bool threadReply);
    void groupChannelConverted(QString channelId);

	/**
	 * Called when new post arrives. Same notification as Channel::onNewPost
	 * @param channel channel, in which the post was added
	 * @param post post
	 */
	void onNewPost (BackendChannel& channel, const BackendPost& post);
    // Successful local REST delivery, independent of incoming notifications.
    void localPostAccepted(BackendChannel& channel, const BackendPost& post);
    void onAllUsers ();

    /**
     * Called when all public and direct channels for all teams are received and filled in storage
     */
    void onAllTeamChannelsPopulated ();
    void ownTeamDiscovered(BackendTeam& team);
    // Initial protocol catalog loading is about to start.
    void accountDataStarting();

    /**
     * Called when the logged-in user was added to a team.
     * In most cases this is a new team
     * @param team
     */
	void onAddedToTeam (BackendTeam&);

    /** Emitted when the logged-in user's flagged_post preference changes. */
    void onFlaggedPostChanged (const QString& postId, bool flagged);

    void onOwnCustomStatusChanged();
    void onNetworkError (uint32_t errorNumber, const QString& errorText);
    void onHttpError (uint32_t errorNumber, const QString& errorText);
    // Raised only after this account's /users/me rejects its own token.
    void authenticationExpired();

    void onWebSocketConnect ();
    // Authenticated hello and replay verification are protocol observations.
    void realtimeStreamConfirmed(bool isReconnect, bool continuityVerified);
    // This session cannot guarantee continuity; the owner may retire it.
    void realtimeRecoveryFailed();
    // The catalog has been reconciled in-place; refresh read cursors from scratch.
    void realtimeGapCatalogRecovered();
    /** Socket reconnection warrants bounded recovery for materialized thread timelines. */
    void onRealtimeRecovered();
    void channelBookmarksChanged(const QString& channelId);
    void onWebSocketDisconnect ();
    void sessionEnding();
    void callsSupportChanged();
    // Relays Mattermost custom_* events to an optional Calls provider.
    // Never exposes the raw WebSocket transport or authentication token.
    void onCallsPluginEvent(const QString& eventName,
                            const QJsonObject& data,
                            const QJsonObject& broadcast);
    void callPostEnded(const QString& channelId, const QString& postId);
    void onWebSocketConnectionStateChanged(WebSocketConnector::ConnectionState state);
    void serverVersionChanged();
    void personalAccessTokenAvailabilityChanged();
    void imageProxyModeChanged();
    void scheduledPostsAvailabilityChanged();
    void scheduledPostsChanged();
    void scheduledSummaryChanged();
    void schedulingDraftChanged();
    void userTyping(const QString& channelId, const QString& parentId, const QString& userId, int lifetimeMs);
    void typingUserResolved(const QString& channelId, const QString& userId);
    void userPosted(const QString& channelId, const QString& parentId, const QString& userId);
    void serverEphemeralPost(const QJsonObject& post);
    void serverInteractiveDialog(const QJsonObject& dialog, const QString& url,
                                 const QString& channelId, const QString& teamId);
    void serverScopedInteractiveDialog(const QJsonObject& dialog, const QString& url,
                                      const QString& channelId, const QString& teamId, const QString& requestContext);
    void serverCustomEvent(const QString& eventName, const QJsonObject& data,
                           const QJsonObject& broadcast);
private:
    void retrieveJoinableTeamsPage(int page, QJsonArray accumulated, QSet<QString> seen,
                                   std::function<void(QJsonArray)> callback, std::function<void()> failed);
    void patchChannelProperties(BackendChannel& channel, const QJsonObject& patch, StatusUpdateResult callback);
    void resetSession(bool clearStorage);
    void recoverCatalogSnapshot(quint64 generation, int attempt);
    void failGapRecovery();
    void applyOwnChannelCatalog(const QJsonArray& channels);
    void notifySessionEnding();
    void fetchChannelMembershipPage(const QString& userId, int page, QJsonArray accumulated,
                                    std::function<void(bool, const QJsonArray&)> callback);
    void scheduleWebSocketRetry();
    void stopWebSocketRetry(bool resetFailures = true);
    void loginAttempt(const BackendLoginData& credentials,
                      std::function<void(const QString&)> callback);
    void retrySavedLogin();
    void stopSavedLoginRetry();
    void loginSuccess (const QJsonDocument& data, const QNetworkReply& reply, std::function<void(const QString&)> callback);
    void resolveChannelPermissions(BackendChannel& channel,
        std::function<void(const QSet<QString>& granted, bool complete)> callback);
    void hasChannelPermissions(BackendChannel& channel, const QStringList& required,
                               std::function<void(bool)> callback);
    // A newly joined team is the only place we need a team-specific fetch.
    void retrieveNewTeamChannels(BackendTeam& team);
private:
    NetworkSessionContext            _networkSession;
    ExternalImagePolicy::ProxyMode _imageProxyMode = ExternalImagePolicy::ProxyMode::Unknown;
    // Account owns the persistent store; this lease covers deferred teardown.
    const std::shared_ptr<Storage>   _storage;
    const IdentityCheck              _checkIdentity;
    Storage&                         storage;
    QPointer<AttachmentUploadService> _attachmentUploads;
    QPointer<PostCreateService>       _postCreator;
    QPointer<ReadReceiptService>       _readReceipts;
    ServerDialogsMap				serverDialogsMap;

    HTTPConnector 					httpConnector;
    WebSocketEventHandler			webSocketEventHandler;
    WebSocketConnector				webSocketConnector;
    BackendLoginData				loginData;
    RequestTracker					requestTracker;
    QSet<QString> _pendingPins;
    QSet<QString> _flaggedPostIds;
    std::unique_ptr<UserPreferencesSync> _preferences;
    QHash<QString, qint64> _lastTypingSentMs;
    QHash<QString, QSet<QString>> _typingProfileRequests;
    QElapsedTimer _typingClock;
    QTimer _savedLoginRetryTimer;
    std::function<void(const QString&)> _savedLoginCompletion;
    bool _restoringLogin = false;
    quint64 _savedLoginGeneration = 0;
    int _savedLoginFailures = 0;
    QTimer _webSocketRetryTimer;
    QElapsedTimer _webSocketNetworkHintClock;
    int _webSocketRetryFailures = 0;
    QTimer 							timeoutTimer;
    bool							isLoggedIn;
    bool							autoLoginEnabledFlag;
    bool _accountDataStarted = false;
    bool _accountCatalogReady = false;
    bool _gapRecoveryPending = false;
    quint64 _gapRecoveryGeneration = 0;
    quint64 _catalogEventRevision = 0;
    bool _lastLoginFailureTransient = false;
    LoginFailure _lastLoginFailure;
    bool _authVerificationInFlight = false;
    bool _authExpiryNotified = false;
    enum class CallsSupport { Unknown, Checking, Available, Unavailable };
    CallsSupport _callsSupport = CallsSupport::Unknown;
    quint64 _callsProbeGeneration = 0;
    bool _accessTokensEnabled = false;
    bool _hasTokenRole = false;
    bool _bookmarksUnsupported = false;
    bool _sessionEndingNotified = false;
    uint64_t						lastStartTime;
    QAtomicInteger<unsigned>				avatarsLoaded;
};

} /* namespace Mattermost */
