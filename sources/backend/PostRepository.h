/**
 * @file PostRepository.h
 * @brief Centralized Mattermost post retrieval and cache ingestion.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#pragma once

#include "backend/ChannelHistoryMode.h"

#include <cstdint>
#include <functional>
#include <memory>

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QSet>
#include <QTimer>
#include <QVariant>
#include <QVector>

#include "HTTPConnector.h"
#include "PostCacheService.h"
#include "PostResidencyLease.h"
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
Q_MOC_INCLUDE("backend/types/BackendChannel.h")
Q_MOC_INCLUDE("backend/types/BackendPost.h")
#endif

namespace Mattermost {

class Backend;
class ConversationsManager;
class Storage;
class BackendChannel;
class BackendPost;
class RealtimeFallbackService;

/**
 * Single active owner of post REST retrieval.
 *
 * Sources own logical index mapping, navigation owns semantic intent, and
 * BackendChannel owns the cached model. This repository owns Mattermost REST
 * pagination details, response normalization, request coalescing and cache
 * ingestion shared by those callers.
 */
class PostRepository final : public QObject
{
    Q_OBJECT
public:
    struct Page {
        QStringList postIds; // chronological: oldest -> newest
        QHash<QString, uint64_t> createAtById; // source cursor metadata, independent of body residency
        QString prevPostId;
        QString nextPostId;
        bool hasNext = false;
        bool hasNextKnown = false; // distinguishes server boundary proof from an omitted field
        bool success = false;
    };

    struct ThreadSearchPage {
        QStringList postIds; // chronological replies, excluding the root
        QHash<QString, uint64_t> createAtById;
        QHash<QString, QString> messages;
        bool hasMore = false;
        bool success = false;
    };
    using ThreadSearchCallback = std::function<void(const ThreadSearchPage&)>;

    struct Context {
        QStringList postIds; // chronological: oldest -> newest
        bool reachedOldest = false;
        bool reachedNewest = false;
        bool success = false;
    };

    struct PostResult {
        QString postId;
        QString channelId;
        QString rootId;
        bool success = false;
    };

    /** One page of a cross-conversation endpoint, preserving server order. */
    struct CollectionPage {
        QVector<QJsonObject> posts;
        bool hasMore = false;
        // Some Mattermost search backends ignore page/per_page and return a
        // complete bounded snapshot. The view can buffer that snapshot and
        // reveal it in client-sized pages instead of repeating the same search.
        bool completeResultSet = false;
        bool success = false;
    };

    using PageCallback = std::function<void(const Page&)>;
    using ContextCallback = std::function<void(const Context&)>;
    using PostCallback = std::function<void(const PostResult&)>;
    using CollectionCallback = std::function<void(const CollectionPage&)>;

    explicit PostRepository(Storage& storage, QObject* parent = nullptr,
                            ConversationsManager* conversations = nullptr);
    ~PostRepository() override;
    void setBackend(Backend* backend);
    void detachBackend(Backend& backend);
    void clear();
    bool online() const;
    PostCacheService& cacheService() { return postCache; }
    void setChannelUpdatesRequested(QObject& consumer, BackendChannel& channel, bool requested,
                                    ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    /** Fetch one post by id and quietly merge it into its known channel cache. */
    void loadPost(const QString& postId, PostCallback callback);

    /**
     * Quietly ingest one authoritative post snapshot that was fetched by a
     * higher-level resolver after its channel became known.
     */
    bool ingestFetchedPost(const QJsonObject& postObject);

    /** Capture the observation at /unread dispatch. Invoke only for the selected target. */
    using UnreadPostIngest = std::function<bool(const QString&, const QJsonObject&)>;
    UnreadPostIngest prepareUnreadPostIngest(BackendChannel& channel);

    /** Fetch the logged-in user's saved/flagged posts, preserving collection order. */
    void loadFlaggedPosts(int page, int perPage, CollectionCallback callback);

    /** Search message posts in one team, or all teams when teamId is empty. */
    void searchPosts(const QString& teamId,
                     const QString& terms,
                     int page,
                     int perPage,
                     CollectionCallback callback);

    /**
     * Search the all-team Recent Mentions projection. Terms are already quoted
     * by the mention policy; the repository owns the OR-search HTTP semantics
     * and collection response normalization.
     */
    void searchRecentMentions(const QString& terms,
                              int page,
                              int perPage,
                              CollectionCallback callback);

    /** Fetch an absolute main-channel page. Replies are deliberately excluded. */
    void loadChannelPage(BackendChannel& channel,
                         int page,
                         int perPage,
                         PageCallback callback, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    /** Load a provenance-backed cached newest main-channel suffix. */
    void loadCachedChannelTail(BackendChannel& channel,
                               int limit,
                               PageCallback callback, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    /** Extend an arbitrary channel window toward older posts from a known post. */
    void loadChannelBefore(BackendChannel& channel,
                           const QString& beforePostId,
                           int perPage,
                           PageCallback callback, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    /** Extend an arbitrary channel window toward newer posts from a known post. */
    void loadChannelAfter(BackendChannel& channel,
                          const QString& afterPostId,
                          int perPage,
                          PageCallback callback, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    /**
     * Load a bounded channel context around a semantic target post. Only a
     * server snapshot fetched by this navigation can replace the target GET.
     */
    void loadChannelAround(BackendChannel& channel,
                           const QString& postId,
                           ContextCallback callback,
                           bool forceContext = false, int perSide = 0,
                           bool targetAlreadyFetched = false, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    /**
     * Fetch a thread page in the forward/down direction. Mattermost treats
     * (fromCreateAt, fromPost) as a compound cursor. When fromPost is supplied
     * with fromCreateAt == 0, the repository resolves the cached post's create_at
     * before issuing the request; it never sends a bare fromPost cursor.
     */
    void loadThreadPage(BackendChannel& channel,
                        const QString& rootId,
                        int perPage,
                        const QString& fromPost,
                        uint64_t fromCreateAt,
                        PageCallback callback);

    static QString threadRequestPath(const QString& rootId, int perPage,
                                     const QString& fromPost, uint64_t fromCreateAt,
                                     const QString& direction);

    /** Read a descending thread page for search without populating the resident timeline. */
    void loadThreadSearchPage(BackendChannel& channel, const QString& rootId,
                              const QString& beforePost, uint64_t beforeCreateAt,
                              int perPage, ThreadSearchCallback callback);

    /** Fetch up to perPage replies immediately older than a known thread post. */
    void loadThreadBefore(BackendChannel& channel,
                          const QString& rootId,
                          const QString& fromPost,
                          uint64_t fromCreateAt,
                          int perPage,
                          PageCallback callback);

    /** Fetch up to perPage replies immediately newer than a known thread post. */
    void loadThreadAfter(BackendChannel& channel,
                         const QString& rootId,
                         const QString& fromPost,
                         uint64_t fromCreateAt,
                         int perPage,
                         PageCallback callback);

    /** Fetch the server newest boundary without relying on thread-summary timestamps. */
    void loadThreadTail(BackendChannel& channel,
                        const QString& rootId,
                        int perPage,
                        PageCallback callback);

    /** Load a provenance-backed cached newest thread-reply suffix. */
    void loadCachedThreadTail(BackendChannel& channel,
                              const QString& rootId,
                              int limit,
                              PageCallback callback);

    /** Seed a disconnected random middle thread window by creation timestamp. */
    void loadThreadFromTime(BackendChannel& channel,
                            const QString& rootId,
                            int perPage,
                            uint64_t fromCreateAt,
                            PageCallback callback);

    /**
     * Record an explicit channel-opening/read gesture. The timestamp is a
     * Mattermost epoch-millisecond value; zero means now.
     */
    void recordChannelOpened(const QString& channelId, quint64 openedAt = 0);

    /** Whether post bodies from this channel may remain materialized in RAM. */
    bool shouldRetainChannelInMemory(const QString& channelId) const;

    /** Retain the actual shared body; register canonical consumers for cache policy. */
    PostResidencyLease leasePost(const BackendPost& post);

    /** True while an external owner retains the canonical body. */
    bool isPostLeased(const QString& channelId, const QString& postId) const;

    /** Whether full post payloads from this channel are worth persisting. */
    bool shouldCacheChannelOnDisk(const QString& channelId) const;

    /**
     * Queue one full WebSocket post snapshot into the persistent cache and
     * return its per-backend observation sequence.
     */
    quint64 cachePostObject(const QJsonObject& postObject);

    /**
     * Invalidate a cached post after delete/reaction-only WebSocket changes and
     * return its per-backend observation sequence.
     */
    quint64 invalidateCachedPost(const QString& postId);

signals:
    void channelPostObserved(BackendChannel& channel, const BackendPost& post);
    void timelineRecoveryRequested();

private:
    struct CacheAccount {
        QString server;
        QString userId;

        bool isValid() const { return !server.isEmpty() && !userId.isEmpty(); }
    };

    struct RequestContext {
        CacheAccount cacheAccount;
        quint64 observationSequence = 0;
        int httpStatus = 0;
    };

    using JsonCallback = std::function<void(QVariant,
                                            const QJsonDocument&,
                                            const RequestContext&)>;

    void deliverServerPost(const QString& channelId, const QJsonObject& post);
    void applyServerPostEdit(const QString& channelId, const QJsonObject& post);
    void coalescedGet(const QString& path, JsonCallback callback);

    void loadChannelAroundCursor(BackendChannel& channel, const QString& postId,
                                 int perSide, ContextCallback callback, bool targetAlreadyFetched,
                                 ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);
    void loadChannelCursor(BackendChannel& channel,
                           const QString& direction,
                           const QString& cursorPostId,
                           int perPage,
                           PageCallback callback,
                           bool quietIngest = false, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed);

    void loadThread(BackendChannel& channel,
                    const QString& rootId,
                    int perPage,
                    const QString& fromPost,
                    uint64_t fromCreateAt,
                    const QString& direction,
                    PageCallback callback);

    CacheAccount currentCacheAccount() const;
    quint64 nextObservationSequence();
    void cachePosts(const CacheAccount& account,
                    const QJsonObject& postsObject,
                    quint64 observationSequence);

    static QStringList channelHistoryOrder(const QJsonObject& posts, ChannelHistoryMode mode);
    static QStringList chronologicalOrder(const QJsonObject& postsObject,
                                          const QString& rootId = QString());
    static QStringList allChronologicalOrder(const QJsonObject& postsObject);
    void ingest(BackendChannel& channel,
                const QJsonObject& postsObject,
                quint64 sourceObservation,
                bool quiet = false);
    void ingestCached(BackendChannel& channel,
                      const QJsonObject& postsObject,
                      quint64 readObservation,
                      bool quiet = false);
    void noteResidentObservation(const QJsonObject& postObject, quint64 observation);
    void noteResidentPostObservation(const QString& postId, quint64 observation);
    void pruneResidentObservations();
    void validateLeasedPosts();
    void queuePostValidation(const QString& key);
    void pumpPostValidation();
    void initializeResidentMemory();
    void noteResidentSnapshot(const QJsonObject& postObject, bool forceAdmission,
                              quint64 serverObservation = 0);
    void scheduleResidentSweep();
    void sweepResidentBodies();
    void releasePostLease(const std::shared_ptr<const BackendPost>& body);

    friend class PostResidencyLease;

    // Must outlive callback/residency members during reverse member destruction.
    bool shuttingDown = false;
    Storage& storage;
    const QPointer<ConversationsManager> conversations;
    QPointer<Backend> backend;
    std::unique_ptr<RealtimeFallbackService> realtimeFallback;
    quint64 sessionGeneration = 0;
    PostCacheService postCache;
    struct ResidentObservation {
        quint64 sequence = 0;
        qint64 touchedAt = 0;
    };
    struct ResidentBodyState {
        qint64 accountedBytes = 0;
        qint64 touchedAt = 0;
        quint64 serverObservation = 0;
        std::weak_ptr<const BackendPost> body;
    };

    QHash<QString, QList<JsonCallback>> inFlightGets;
    QHash<QString, qint64> channelOpenedAtByAccount;
    QHash<QString, ResidentObservation> residentObservations;
    QHash<QString, ResidentBodyState> residentBodies;
    // Only active canonical bodies, for bounded recovery enumeration. The
    // ownership control block is the single source of the reference count.
    QHash<QString, std::weak_ptr<const BackendPost>> activeBodies;
    QStringList postValidationQueue;
    QSet<QString> postValidationPending;
    quint64 postRecoveryFence = 0;
    int postValidationInFlight = 0;
    quint64 postValidationGeneration = 0;
    qint64 residentAccountedBytes = 0;
    QTimer residentSweepTimer;
    bool residentSweepPending = false;
    quint64 observationSequence = 0;
};

} // namespace Mattermost
