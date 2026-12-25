/**
 * @file ChannelActivityTracker.h
 * @brief Tracks recent and unread channel activity independently of the UI.
 */

#pragma once

#include <cstdint>

#include <QHash>
#include <QJsonObject>
#include <QString>

namespace Mattermost {

class ChannelActivityTracker
{
public:
    using ReadRoots = QHash<QString, quint64>;
    struct Entry {
        ReadRoots readRoots;
        void pruneRoots()
        {
            for (auto it = readRoots.begin(); it != readRoots.end();) {
                if (it.value() <= lastViewedAt)
                    it = readRoots.erase(it);
                else
                    ++it;
            }
        }
        uint64_t lastViewedAt = 0;
        // Confirmed membership/acknowledgement cursor, never a locally
        // optimistic mark-as-viewed or a recent-channel preference.
        uint64_t serverLastViewedAt = 0;
        uint64_t lastActivityAt = 0;
        uint64_t approximateViewAt = 0;
        uint64_t openTimeAt = 0;

        uint64_t readMessageCount = 0;
        uint64_t readRootMessageCount = 0;
        // Distinct live roots since the last complete total, including
        // ties at its timestamp. WebSocket delivery need not be ordered.
        uint64_t observedRootTotal = 0;
        uint64_t rootSnapshotAt = 0;
        QHash<QString, quint64> liveRoots;
        uint64_t mentionCount = 0;
        uint64_t rootMentionCount = 0;
        // Live badge increments since the last membership snapshot are not persisted.
        uint64_t liveRootMentions = 0;
        uint64_t liveReplyMentions = 0;

        // A websocket own-post event can arrive before Mattermost advances the
        // membership read counters. Keep those already-read posts as a local
        // count credit so a later channel snapshot cannot resurrect them as
        // unread. A membership/read acknowledgement consumes the credit once
        // its absolute counter advances.
        uint64_t pendingOwnMessageCount = 0;
        uint64_t pendingOwnRootMessageCount = 0;
        bool membershipInitialized = false;
        bool membershipNeedsRebase = false;
        bool rootMembershipInitialized = false;

        bool hasReadRootMessageCount = false;
        bool hasRootMentionCount = false;
        bool rootUnreadMode = false;

        bool serverUnreadActivity = false;
        bool runtimeUnreadActivity = false;
        bool runtimeReplyUnreadActivity = false;
        uint64_t urgentMentionCount = 0;
        bool runtimeUrgent = false;
        bool runtimeReplyUrgent = false;
        bool serverMentioned = false;
        bool runtimeMentioned = false;
        bool runtimeReplyMentioned = false;
        bool muted = false;
        bool tracked = false;
    };

    bool recordReadRoot(const QString& channelId, const QString& id, quint64 createdAt);
    ReadRoots readRoots(const QString& channelId) const;
    void clear();
    /** Keep the visible state until the first membership snapshot of a new session. */
    void beginMembershipEpoch();
    QJsonObject sidebarMembership(const QString& channelId) const;

    void setMembership(const QString& channelId, uint64_t lastViewedAt,
                       uint64_t readMessageCount, uint64_t readRootMessageCount,
                       bool hasReadRootMessageCount, uint64_t mentionCount,
                       uint64_t rootMentionCount, bool hasRootMentionCount, bool muted,
                       uint64_t urgentMentionCount = 0);
    void reconcileObservedActivity(const QString& channelId);
    void synchronizeChannel(const QString& channelId, uint64_t lastPostAt,
                            uint64_t totalMessageCount, uint64_t totalRootMessageCount,
                            bool hasTotalRootMessageCount, bool collapsedThreadsEnabled,
                            uint64_t lastRootAt = 0);
    void recordPost(const QString& channelId, uint64_t createdAt, bool ownPost,
                    bool threadReply, bool mentioned, const QString& postId = {}, bool urgent = false);
    void recordViewed(const QString& channelId, uint64_t viewedAt,
                      uint64_t totalMessageCount, uint64_t totalRootMessageCount,
                      bool hasTotalRootMessageCount);
    /** Apply a confirmed channel_viewed/POST acknowledgement. */
    void recordServerViewed(const QString& channelId, uint64_t viewedAt,
                            uint64_t totalMessageCount, uint64_t totalRootMessageCount,
                            bool hasTotalRootMessageCount);
    /** Apply the authoritative response from POST /posts/{id}/set_unread. */
    void markUnread(const QString& channelId, uint64_t lastViewedAt,
                    uint64_t readMessageCount, uint64_t readRootMessageCount,
                    bool hasReadRootMessageCount, uint64_t mentionCount,
                    uint64_t rootMentionCount, bool hasRootMentionCount, bool checkpoint = false,
                    uint64_t urgentMentionCount = 0);
    void setRecencyTimes(const QString& channelId, uint64_t approximateViewAt,
                         uint64_t openTimeAt);
    void setOpenTime(const QString& channelId, uint64_t openTimeAt);
    void setMentioned(const QString& channelId, bool mentioned);
    void setMuted(const QString& channelId, bool muted);

    bool isTracked(const QString& channelId) const;
    bool isUnread(const QString& channelId) const;
    /** Unread span including live CRT roots, excluding known self-post credits. */
    uint64_t unreadCount(const QString& channelId,
                         uint64_t totalMessages,
                         uint64_t totalRootMessages,
                         bool rootsOnly = false) const;
    bool hasUrgentMention(const QString& channelId) const
    {
        const auto it = entries.constFind(channelId);
        return it != entries.cend() && (it->urgentMentionCount || it->runtimeUrgent
            || (!it->rootUnreadMode && it->runtimeReplyUrgent));
    }
    bool hasMention(const QString& channelId) const;
    uint64_t unreadMentionCount(const QString& channelId) const;
    /** Whether CRT root counters, rather than all-message counters, define parent unread state. */
    bool usesRootUnreadCounts(const QString& channelId) const;
    uint64_t activityTime(const QString& channelId) const;
    /** Latest observed message timestamp, independent of read/view activity. */
    uint64_t lastMessageTime(const QString& channelId) const;
    uint64_t lastViewedTime(const QString& channelId) const;
    uint64_t lastServerViewedTime(const QString& channelId) const;
    uint64_t recentTime(const QString& channelId) const;

    uint64_t approximateViewTime(const QString& channelId) const
    {
        const auto it = entries.constFind(channelId);
        return it == entries.cend() ? 0 : it->approximateViewAt;
    }

    /** Raw Mattermost channel_open_time preference; message traffic never changes it. */
    uint64_t openTime(const QString& channelId) const
    {
        const auto it = entries.constFind(channelId);
        return it == entries.cend() ? 0 : it->openTimeAt;
    }

private:
    QHash<QString, Entry> entries;
};

} // namespace Mattermost
