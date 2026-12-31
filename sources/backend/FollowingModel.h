#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QVariantMap>

#include "ThreadFollowService.h"

namespace Mattermost {

class Backend;
class ConversationsManager;
class Storage;
class BackendChannel;
class BackendPost;

/**
 * Shared semantic data backing the Following and Attention sidebar projections.
 *
 * The model owns the loaded followed-thread snapshot, current unread DM/GM
 * entries, synthetic root mentions and each entry's local resume cursor. Views
 * own only presentation details such as selection retention. Read progress is
 * reported by ChatLogWidget from concrete viewport visibility; activating either
 * sidebar projection must never mutate read state directly.
 */
class FollowingModel final : public QObject
{
    Q_OBJECT
public:
    enum class Kind {
        Conversation,
        Thread,
    };

    enum class ResumeState {
        Unknown,
        FirstUnread,
        AtEnd,
    };

    struct Entry {
        Kind kind = Kind::Conversation;
        QString channelId;
        QString threadId;
        QString teamId;
        QString authorId;
        QString message;

        uint64_t lastViewedAt = 0;
        uint64_t lastReplyAt = 0;
        uint64_t attentionSince = 0;

        int unreadReplies = 0;
        int unreadMentions = 0;
        bool unread = false;
        bool mentioned = false;
        bool urgent = false;
        bool synthetic = false;
        bool personalRootMention = false;
        bool hasAttachment = false;
        bool muted = false;

        ResumeState resumeState = ResumeState::Unknown;
        QString firstUnreadPostId;
        QString readThroughPostId;
        uint64_t readThroughCreateAt = 0;

        // Suppress a CRT response that predates an already-issued local read.
        // This watermark is on Mattermost's server post timeline
        // (create_at/last_reply_at), never on the client's wall clock.
        bool readAcknowledgementPending = false;
        uint64_t readAcknowledgementAt = 0;

        bool isThread() const { return kind == Kind::Thread; }
        bool requiresAttention() const
        {
            return unread || unreadReplies > 0 || unreadMentions > 0;
        }
        bool hasLocalProgress() const { return !readThroughPostId.isEmpty(); }
    };

    explicit FollowingModel(Storage& storage, ConversationsManager& conversations,
                            QObject* parent = nullptr);
    void setBackend(Backend* backend);
    void detachBackend(Backend& backend);
    void clear();

    using MentionDetector = std::function<bool(const QString&, const QString&)>;
    void setPersonalMentionDetector(const MentionDetector& detector) { personalMention_ = detector; }
    bool hasPersonalMention(const Entry& entry) const;
    bool manuallyUnread(const QString& channelId, const QString& threadId) const;
    // Temporary Activity rows never own unread state or read checkpoints.
    void loadOlderThreads();
    using Summary = ThreadFollowService::ThreadSummary;
    void setThreadTreeEnabled(bool enabled);
    const QHash<QString, Summary>& treeHistory() const;
    QSet<QString> threadChannels(bool includeHistory) const;
    QVector<int> threadIndexes(const QString& channel) const;
    QSet<QString> historyIds(const QString& channel) const;
    bool treeHistoryFailed() const { return tree_ && tree_->failed; }
    void pruneTreeHistory(quint64 since);
    void requestTreeHistory(QSet<QString> teams, quint64 since);
    void clearOlderThreads();
    const QHash<QString, Entry>& olderThreads() const { return olderThreads_; }
    const QVector<Entry>& entries() const { return entries_; }
    const Entry* findEntry(const QString& channelId,
                           const QString& threadId = QString()) const;

    QString manualUnreadPostId(const QString& channelId, const QString& threadId) const;

    /** Request the shared followed-thread snapshot if it is known to be stale. */
    void ensureThreadsFresh();

    /** Force one followed-thread reconciliation, coalescing concurrent callers. */
    void refreshThreads();

    /** Reconcile CRT state after Mattermost reports a thread_updated event. */
    void noteThreadUpdated();

    /**
     * Advance the local high-water mark through a post whose lower edge was
     * actually visible. The next cached semantic post becomes FirstUnread; only
     * an authoritative source end becomes AtEnd. Back-scrolling cannot regress
     * this boundary. Random non-Following chats never allocate cursor state.
     * For a parent conversation using CRT root counters, rootOnlyConversation
     * excludes cached thread replies from the parent resume sequence.
     */
    // The frontend has already established lower-edge visibility and applied
    // its view-local manual-unread gate.
    void observeVisiblePost(ConversationsManager& conversations, BackendChannel& channel,
                            const QString& rootId, const BackendPost& post,
                            bool sourceTailRead, bool positionAuthoritative);
    // A partial channel checkpoint requires a concrete next unread post;
    // threads use their dedicated timestamp API.
    bool checkpointReadThrough(ConversationsManager& conversations, const QString& channelId,
                               const QString& rootId, quint64 timestamp,
                               const QString& nextUnreadPostId,
                               const std::function<void(bool)>& completed);
    void reconcileReadCheckpoint(ConversationsManager& conversations, BackendChannel& channel,
                                 const QString& rootId, quint64 observedAuthoritativeTailAt);
    void requestMarkUnread(ConversationsManager& conversations, BackendChannel& channel,
                           const QString& rootId, const QString& postId, quint64 createAt,
                           const QString& teamContextId,
                           const std::function<void(bool)>& completed);

    void observeReadThrough(const QString& channelId,
                            const QString& threadId,
                            const BackendPost& post,
                            bool sourceAtEnd,
                            bool rootOnlyConversation = false);

    /** A synthetic root mention may be acknowledged independently of its channel. */
    void acknowledgeVisibleSyntheticMention(const QString& channelId,
                                            const QString& postId);

    /** Keep an explicit server-backed Mark as unread in Attention until it is read again. */
    void markPostUnread(const QString& channelId, const QString& threadId,
                        const QString& postId, uint64_t createAt);

    /** Optimistically acknowledge a followed thread and reconcile with CRT. */
    void markThreadRead(const QString& teamId,
                        const QString& threadId,
                        std::function<void(bool)> callback = {},
                        bool explicitRead = false);

signals:
    // Empty only when an account-wide snapshot or reset changed the projection.
    void changed(QString channelId);
    void threadSnapshotReady(QSet<QString> channels);
    void treeHistoryChanged(QSet<QString> channels, bool failed);

private:
    friend class AccountTestSession;
    void reconcileCatalog();
    void seedCachedMentions();

    Entry* findEntryMutable(const QString& channelId, const QString& threadId);
    int threadIndex(const QString& threadId) const;
    Entry* findThreadMutable(const QString& threadId);
    const Entry* findThread(const QString& threadId) const;

    void syncConversations();
    bool syncConversation(const QString& channelId);
    bool projectConversation(const BackendChannel& channel, Entry& entry);
    bool noteIncomingPost(BackendChannel& channel, const BackendPost& post);
    bool noteMention(BackendChannel& channel, const BackendPost& post);
    void channelViewed(const QString& channelId, quint64 viewedAt);
    void scheduleThreadRefresh();
    void scheduleAutoUnfollow();
    void scanInactiveThreads();
    void checkNextSubscription(quint64 generation);
    void verifySubscription(quint64 generation, const ThreadFollowService::ThreadSummary& thread);
    void advanceSubscriptions(quint64 generation);
    void saveSubscriptionActivity();
    bool canUnfollow(const ThreadFollowService::ThreadSummary& thread) const;
    QSet<QString> applyThreadSnapshot(QVector<ThreadFollowService::ThreadSummary> threads);

    QString nextCachedPostId(const BackendChannel& channel,
                             const QString& threadId,
                             const BackendPost& after,
                             bool rootOnlyConversation) const;
    static bool isAfter(uint64_t lhsCreateAt,
                        const QString& lhsId,
                        uint64_t rhsCreateAt,
                        const QString& rhsId);
    static void noteAttentionTransition(Entry& entry, bool wasAttention);
    static bool noteIncomingForResume(Entry& entry, const BackendPost& post);

    struct ManualUnreadMarker {
        QString channelId;
        QString threadId;
        QString postId;
        uint64_t createAt = 0;
    };

    Storage& storage_;
    ConversationsManager& conversations_;
    QPointer<Backend> backend_;
    QPointer<QObject> sessionConnections_;
    quint64 sessionGeneration_ = 0;
    bool catalogReady_ = false;
    bool initialized_ = false;
    MentionDetector personalMention_;
    QHash<QString, uint64_t> personalMentionTimes_;
    QHash<QString, ManualUnreadMarker> manualUnreadMarkers_;
    QSet<QString> manualAttentionKeys_;
    QVector<Entry> entries_;
    void indexLastThread();
    void rebuildThreadIndex();
    using Cursor = ThreadFollowService::Cursor;
    Cursor recentCursor_;
    struct ThreadTree {
        QObject events;
        QHash<QString, QVector<int>> byChannel;
        QHash<QString, int> byId;
        Cursor cursor, pending;
        QHash<QString, Summary> history;
        QHash<QString, QSet<QString>> historyByChannel;
        QSet<QString> teams, resolving, stale;
        QHash<QString, QString> newFollows;
        QHash<QString, quint64> coveredSince;
        quint64 lastPrunedSince = 0, since = 0;
        bool failed = false;
    };
    std::unique_ptr<ThreadTree> tree_;
    void connectThreadTree();
    void rememberTreeRow(const Summary& row);
    void forgetTreeRow(const QString& id);
    QString takeTreeRow(const QString& id);
    // Shared continuation metadata. Payloads live only in the consuming projections.
    struct HistoryPage {
        QStringList ids;
        QString next;
        quint64 oldest = 0, since = 0;
    };
    using PageKey = QPair<QString, QString>; // team and before (direct coverage fixed per snapshot)
    QHash<PageKey, HistoryPage> pages_;
    using PageCallback = ThreadFollowService::ThreadListCallback;
    struct PendingRead {
        Cursor cursor;
        QVector<std::function<void(bool, const HistoryPage&, const QVector<Summary>&)>> waiters;
    };
    QHash<PageKey, PendingRead> reads_;
    void readHistoryPage(const Cursor& cursor, const QString& team, PageCallback done);
    void readActivityPage(Cursor cursor, int index, QVector<Summary> rows);
    void trimPages();
    void resetPages();
    void finishActivityPage(const Cursor& page, QVector<Summary> threads);
    void resolveNewFollows();
    void continueTreeHistory();
    ThreadFollowService::Cursor olderCursor_;
    ThreadFollowService::Cursor pendingPage_;
    QHash<QString, Entry> olderThreads_;
    QTimer autoUnfollowTimer_;
    quint64 autoUnfollowGeneration_ = 0;
    QVector<ThreadFollowService::ThreadSummary> inactiveThreads_;
    QSet<QString> changedDuringScan_;
    bool scanning_ = false;
    QString subscriptionKey_;
    QVariantMap subscriptionActivity_;
    uint64_t inactiveBefore_ = 0;
    QTimer threadRefreshTimer_;
    Cursor threadRefreshInFlight_;
    bool threadRefreshRequested_ = false;
    bool threadSnapshotDirty_ = true;
};

} // namespace Mattermost
