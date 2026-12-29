/**
 * @file ConversationsManager.h
 * @brief Account conversation membership, categories and read/notification state.
 */

#pragma once

#include <functional>
#include <memory>

#include <QHash>
#include <QJsonArray>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <QVector>

#include "backend/ChannelActivityTracker.h"
#include "backend/PostLengthPolicy.h"
#include "backend/SidebarTeamState.h"
#include "backend/HTTPConnector.h"

namespace Mattermost {

class Backend;
class Storage;
class BackendChannel;
class BackendPost;
class BackendTeam;

class ConversationsManager : public QObject {
    Q_OBJECT
public:
    explicit ConversationsManager(Storage& storage, QObject* parent = nullptr);
    ~ConversationsManager() override;
    void setBackend(Backend* backend);
    void detachBackend(Backend& backend);
    // Start once per session, when the protocol begins loading its catalog.
    void startSessionProjection();
    QJsonObject sidebarSnapshot() const;
    void restoreSidebarSnapshot(const QJsonObject& snapshot, const QJsonObject& catalog,
                                const QString& savedUserId = {});
    void clear();

    // Local desktop rules never alter server unread or mention semantics.
    struct NotificationRule {
        qint64 until = 0; // Epoch milliseconds, negative for indefinite.
        // Persisted values. More restrictive modes win between peer categories.
        enum class Mode { Inherit = 0, AlwaysSound = 1, AlwaysPopup = 2, Silent = 3, Off = 4 };
        Mode mode = Mode::Inherit;
        bool active() const { return mode != Mode::Inherit || paused(); }
        bool silent() const { return mode == Mode::Silent; }
        bool paused() const;
        void include(NotificationRule other);
    };
    QString notificationChannelName(const QString& id) const;
    void restoreNotificationLabels(const QHash<QString, QString>& names);
    void resolveNotificationChannelName(const QString& id);
    QStringList notificationRuleIds(bool category) const;
    const SidebarCategory* notificationCategory(const QString& id) const;
    void loadNotificationRules(const QString& accountId);
    NotificationRule notificationRule(const QString& id, bool category) const;
    void setNotificationRule(const QString& id, bool category, NotificationRule rule);
    NotificationRule effectiveNotifications(const QString& channelId) const;
    bool individuallyMuted(const QString& id) const { return mutedChannelIds.contains(id); }

    bool isChannelMuted(const BackendChannel& channel) const;
    bool isChannelFavorite(const BackendChannel& channel,
                           const QString& teamId = {}) const;
    // Changes one team's server-owned categories; works for channels, DMs
    // and group DMs without modifying the Favorites sorting mode.
    void setChannelFavorite(const QString& teamId, const QString& channelId,
                            bool favorite, std::function<void(bool)> callback = {});
    // Single category-move implementation shared by sidebar, chat header
    // and context menus. Preserves both categories' existing sort modes.
    void moveChannelToCategory(const QString& teamId, const QString& channelId,
                               const QString& targetCategoryId,
                               std::function<void(bool)> callback = {});
    // Semantic drag commands. Current channel is a view-local hint for the
    // existing visibility policy; no presentation object is retained.
    bool moveChannelRelative(const QString& teamId, const QString& sourceCategoryId,
                             const QString& targetCategoryId, const QString& channelId,
                             const QString& targetChannelId, bool afterTarget,
                             bool explicitPosition, const QString& currentChannelId = {},
                             std::function<void(bool)> callback = {});
    bool moveCategoryRelative(const QString& teamId, const QString& categoryId,
                              const QString& targetCategoryId, bool afterTarget,
                              std::function<void(bool)> callback = {});
    void removeChannelFromCustomCategory(const QString& teamId,
                                         const QString& channelId,
                                         std::function<void(bool)> callback = {});
    void markCategoryRead(const QString& teamId, const QString& categoryId,
                          std::function<void(bool)> callback = {});
    void markChannelsRead(const QStringList& channelIds, std::function<void(bool)> callback = {});
    bool isChannelMuted(const QString& channelId) const;
    bool hasUrgentMention(const QString& channelId) const
    {
        return activityTracker.hasUrgentMention(channelId);
    }
    bool hasUnreadMention(const QString& channelId) const;
    uint64_t unreadMentionCount(const QString& channelId) const
    {
        return activityTracker.unreadMentionCount(channelId);
    }
    void setChannelMentioned(const QString& channelId, bool mentioned);

    // Candidate index only. Recheck channel lifetime, visibility and read policy at use.
    const QSet<QString>& unreadCandidates() const { return unreadIds_; }
    QStringList favoriteChannelIds() const { return favoriteTeams_.uniqueKeys(); }
    enum class ActivityFavorite { Hidden, Read, Unread };
    ActivityFavorite activityFavorite(const BackendChannel& channel, bool includeMuted) const;
    bool isChannelTracked(const QString& channelId) const;
    bool isChannelUnread(const BackendChannel& channel) const;
    /** True when parent-channel unread state intentionally excludes CRT replies. */
    bool usesRootUnreadCounts(const BackendChannel& channel) const;
    uint64_t channelActivityTime(const BackendChannel& channel) const;
    uint64_t channelLastMessageTime(const BackendChannel& channel) const;
    uint64_t channelRecentTime(const BackendChannel& channel) const;
    void observeThreadRoot(const BackendChannel& channel, const BackendPost& post);
    ChannelActivityTracker::ReadRoots readRoots(const QString& channelId) const
    {
        return activityTracker.readRoots(channelId);
    }
    uint64_t channelUnreadSpan(const BackendChannel& channel, bool rootsOnly) const;
    uint64_t channelUnreadMessageCount(const BackendChannel& channel,
                                      bool rootsOnly = false) const;
    uint64_t channelLastViewedTime(const QString& channelId) const
    {
        return activityTracker.lastViewedTime(channelId);
    }
    /** Server-confirmed read boundary for desktop notification eligibility. */
    uint64_t channelLastServerViewedTime(const QString& channelId) const
    {
        return activityTracker.lastServerViewedTime(channelId);
    }
    uint64_t channelOpenTime(const QString& channelId) const
    {
        return activityTracker.openTime(channelId);
    }
    QStringList visibleChannelIds(const SidebarCategory& category, bool applySearch = true,
                                  const BackendChannel* currentChannel = nullptr) const;
    // Account-wide DM/GM visibility, derived from canonical Storage channels.
    // No server team/category iteration; the one-account UI keeps its original
    // server category ordering via visibleChannelIds().
    // Activity uses the ordinary recent catalog, not the transient Channels search.
    QStringList visibleDirectConversationIds(const BackendChannel* current = nullptr,
                                             bool applySearch = true, int extra = 0, bool* more = nullptr) const;
    bool setConversationSearchTerm(const QString& term);
    bool conversationSearchActive() const { return !_conversationSearchTerm.isEmpty(); }
    void acknowledgeChannelRead(BackendChannel& channel);
    void markChannelViewedLocally(const BackendChannel& channel);
    void applyServerChannelViewed(const BackendChannel& channel, uint64_t viewedAt);
    void markPostUnread(const QString& postId, std::function<void(bool)> callback = {});
    /** Persist a partial cursor through the NEXT unread post; one in flight per channel. */
    void checkpointChannelRead(const QString& channelId,
                               const QString& nextUnreadPostId,
                               std::function<void(bool)> callback = {});
    /** Apply the server's post_unread event to this client's read watermark. */
    void applyServerPostUnread(const QString& channelId, const QJsonObject& data);
    /** Reconcile unread state after a post deletion, including cold channels. */
    void reconcileDeletedUnreadPost(const QString& channelId, uint64_t createdAt,
                                    const QString& authorId, bool threadReply);
    void synchronizeChannelActivity();
    /** Require fresh membership/read cursors and preferences on next fetch. */
    void invalidateCachedReads();
    void refreshAccountSnapshot();
    /** Mirror webapp loadNewDM/GMIfNeeded for confirmed message activity. */
    void resurfaceDirectConversation(BackendChannel& channel, uint64_t activityAt);
    bool canHideDirectConversation(const BackendChannel& channel) const;
    // Hide the global DM/GM preference, not the membership or category placement.
    void hideDirectConversation(BackendChannel& channel, std::function<void(bool)> callback = {});
    void admitStoredConversation(BackendChannel& channel, bool refreshExisting = false);

    void retrieveChannelMemberships(std::function<void()> callback = {});
    void retrieveChannelPreferences(std::function<void()> callback = {});
    void retrieveClientConfig(std::function<void()> callback = {});
    int maxPostSize() const;
    void setChannelMuted(BackendChannel& channel, bool muted,
                         std::function<void(bool)> callback = {});

    void retrieveCategories(BackendTeam& team,
                            std::function<void(const SidebarTeamState&)> callback = {},
                            std::function<void()> errorCallback = {},
                            bool storeResponse = true);
    const SidebarTeamState* teamState(const QString& teamId) const;
    SidebarTeamState* teamState(const QString& teamId);
    void applyLocalTeamState(const QString& teamId, SidebarTeamState state);

    void createCategory(const QString& teamId, const QString& displayName,
                        std::function<void(const SidebarCategory&)> callback = {},
                        const QString& insertBeforeCategoryId = {},
                        std::function<void()> errorCallback = {});
    void setCategorySorting(const QString& teamId, const QString& categoryId,
                            const QString& sorting, std::function<void(bool)> callback = {});
    void deleteCategory(const QString& teamId, const QString& categoryId,
                        std::function<void(bool)> callback = {});
    void setCategoryCollapsed(const QString& teamId, const QString& categoryId, bool collapsed);
    void updateCategory(const SidebarCategory& category,
                        std::function<void(const SidebarCategory&)> callback = {},
                        std::function<void()> errorCallback = {},
                        bool storeResponse = true);
    void updateCategories(const QString& teamId, const QVector<SidebarCategory>& categories,
                          std::function<void(const SidebarTeamState&)> callback = {},
                          std::function<void()> errorCallback = {},
                          bool storeResponse = true);
    void updateCategoryOrder(const QString& teamId, const QStringList& order,
                             std::function<void()> callback = {},
                             std::function<void()> errorCallback = {},
                             bool storeResponse = true);

signals:
    void notificationRulesChanged();
    void notificationChannelNameChanged(const QString& id);
    void channelMutedChanged(const QString& channelId, bool muted);
    void channelMentionedChanged(const QString& channelId, bool mentioned);
    void channelActivityChanged(const QString& channelId);
    void explicitChannelReadAcknowledged(const QString& channelId, quint64 viewedAt);
    /** Server watermark moved backwards (possibly from another device). */
    void channelUnreadRewound(const QString& channelId, const QString& postId);
    void channelActivityReset();
    void categoriesChanged(const QString& teamId);
    void conversationSearchChanged();

private:

    QString currentUserId() const;
    QString categoriesPath(const QString& teamId) const;
    void recordChannelPost(BackendChannel& channel, const BackendPost& post);
    void invalidateDeletedUnreadCheck(const QString& channelId);
    void recordChannelViewed(const BackendChannel& channel);
    void updateCollapsedThreadsMode();
    bool isDirectChannelManuallyHidden(const BackendChannel& channel) const;
    void applyChannelMemberships(const QJsonArray& memberships, bool partial = false);
    void finishMembershipLoad();
    void finishPreferenceLoad();
    void applyChannelPreferences(const QJsonArray& preferences, bool snapshot = true, bool deleted = false);
    void storeCategories(QString teamId, SidebarTeamState state,
                         std::function<void(const SidebarTeamState&)> callback,
                         std::function<void()> errorCallback, bool storeResponse);
    void rebuildCategoryIndexes();
    void sendCategoryCollapse(const SidebarCategory& category);
    void commitSidebarMove(const QString& teamId, const SidebarTeamState& before,
                           const SidebarTeamState& optimistic, const QStringList& changedCategories,
                           std::function<void(bool)> callback = {});

    Storage& storage_;
    QPointer<Backend> backend;
    QPointer<QObject> sessionConnections;
    bool sessionProjectionStarted = false;
    QPointer<HTTPConnector> httpConnector;
    void saveNotificationRules();
    QHash<QString, QString> notificationChannelNames;
    QString notificationSettingsKey;
    QHash<QString, NotificationRule> conversationRules;
    QHash<QString, NotificationRule> categoryRules;
    QHash<QString, NotificationRule> inheritedRules;
    QSet<QString> mutedChannelIds;
    QSet<QString> mutedCategoryChannelIds;
    QString _conversationSearchTerm;
    QMap<QString, SidebarTeamState> categoriesByTeam;
    QSet<QString> refreshedCategoryTeams;
    QHash<QString, quint64> sidebarMutationGeneration;
    // One PUT per (team, category) at a time. True means another toggle arrived.
    QHash<QPair<QString, QString>, bool> pendingCategoryCollapses;
    ChannelActivityTracker activityTracker;
    QSet<QString> unreadIds_;
    QMultiHash<QString, QString> nonDirectCategoryTeams_;
    QMultiHash<QString, QString> favoriteTeams_;
    // Only the latest server verification may issue a read receipt. Incoming
    // posts, explicit read/unread actions, and session resets invalidate it.
    QHash<QString, quint64> _pendingDeletedUnreadChecks;
    quint64 _nextDeletedUnreadCheckId = 0;

    void sendPostUnread(const QString& postId, std::function<void(bool)> callback);
    struct PendingReadCheckpoint {
        QString postId;
        bool fullReadRequested = false;
        quint64 bulkViewedAt = 0;
    };
    QHash<QString, PendingReadCheckpoint> pendingReadCheckpoints_;
    QSet<QString> recentReadCheckpointIds_;

    QMap<QString, bool> directChannelVisibility;
    QMap<QString, bool> groupChannelVisibility;
    // One outstanding hide per conversation; true means activity arrived
    // while the request was pending and must supersede the hide.
    QHash<QString, std::shared_ptr<bool>> pendingDirectHides;
    int visibleDirectMessagesLimit = 40;

    QVector<std::function<void()>> membershipWaiters;
    QVector<std::function<void()>> preferenceWaiters;
    quint64 membershipRequestGeneration = 0;
    quint64 catalogSnapshotGeneration = 0;
    bool membershipsLoading = false;
    bool membershipsLoaded = false;
    bool preferencesLoaded = false;

    QString collapsedThreadsConfig;
    bool hasCollapsedThreadsPreference = false;
    bool collapsedThreadsPreference = false;
    bool collapsedThreadsEnabled = false;
};

} // namespace Mattermost
