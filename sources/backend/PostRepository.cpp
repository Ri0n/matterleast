#include "PostRepository.h"
#include "PostSearchOrder.h"

#include "PostPageCursorMetadata.h"
#include "QByteArrayCreator.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QSet>
#include <QSignalBlocker>
#include <QVariant>
#include <QVarLengthArray>

#include "Backend.h"
#include "ConversationsManager.h"
#include "NetworkRequest.h"
#include "RealtimeFallbackService.h"
#include "Storage.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"

namespace Mattermost {
namespace {

Q_LOGGING_CATEGORY(lcTimelineRepository, "mattermost.timeline.repository", QtWarningMsg)

constexpr int ContextFetchPerSide = 30;
constexpr int ResidentObservationPruneThreshold = 16384;
constexpr qint64 ResidentObservationLifetimeMs = 60LL * 60 * 1000;

struct OrderedPost {
    QString id;
    uint64_t createAt = 0;
};

struct AroundState {
    QPointer<BackendChannel> channel;
    QString postId;
    PostRepository::Page before;
    PostRepository::Page after;
    PostRepository::ContextCallback callback;
    int pending = 3;
    bool failed = false;
};

struct DirectPostState {
    PostRepository::PostCallback callback;
    std::function<void()> settled;
    bool cacheDone = false;
    bool httpDone = false;
    bool delivered = false;
};

QStringList sortedPostIds(const QJsonObject& postsObject,
                          const std::function<bool(const QString&, const QString&)>& include)
{
    QVector<OrderedPost> ordered;
    ordered.reserve(postsObject.size());
    for (auto it = postsObject.constBegin(); it != postsObject.constEnd(); ++it) {
        if (!it->isObject()) {
            continue;
        }
        const QJsonObject object = it->toObject();
        const QString id = object.value(QStringLiteral("id")).toString(it.key());
        if (id.isEmpty()) {
            continue;
        }
        const QString rootId = object.value(QStringLiteral("root_id")).toString();
        if (include && !include(id, rootId)) {
            continue;
        }
        ordered.push_back(OrderedPost {
            id,
            object.value(QStringLiteral("create_at")).toVariant().toULongLong(),
        });
    }

    std::sort(ordered.begin(), ordered.end(), [](const OrderedPost& lhs, const OrderedPost& rhs) {
        if (lhs.createAt != rhs.createAt) {
            return lhs.createAt < rhs.createAt;
        }
        return lhs.id < rhs.id;
    });

    QStringList result;
    result.reserve(ordered.size());
    for (const OrderedPost& post : ordered) {
        result.push_back(post.id);
    }
    return result;
}

// Normalize keys once per hit, including full snapshots returned by
// servers that ignore pagination. The normal ten-hit page fits inline.
void sortSearchPage(QVector<QJsonObject>& posts)
{
    if (posts.size() < 2)
        return;

    struct Hit {
        quint64 time;
        QString id;
        QJsonObject post;
    };
    QVarLengthArray<Hit, 16> hits;
    hits.reserve(posts.size());
    for (const auto& post : std::as_const(posts))
        hits.append(Hit{post.value(QStringLiteral("create_at")).toVariant().toULongLong(),
                        post.value(QStringLiteral("id")).toString(), post});
    std::sort(hits.begin(), hits.end(), [](const Hit& lhs, const Hit& rhs) {
        return PostSearchOrder::precedes(lhs.time, lhs.id, rhs.time, rhs.id);
    });
    for (int i = 0; i < hits.size(); ++i)
        posts[i] = std::move(hits[i].post);
}

PostRepository::CollectionPage collectionPageFromDocument(
    QVariant status, const QJsonDocument& doc, int perPage)
{
    PostRepository::CollectionPage result;
    if (status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
        return result;
    }

    const QJsonObject root = doc.object();
    const QJsonObject objects = root.value(QStringLiteral("posts")).toObject();
    const QJsonArray order = root.value(QStringLiteral("order")).toArray();
    QSet<QString> seen;

    for (const QJsonValue& value : order) {
        const QString id = value.toString();
        const QJsonValue postValue = objects.value(id);
        if (id.isEmpty() || seen.contains(id) || !postValue.isObject()) {
            continue;
        }
        seen.insert(id);
        result.posts.push_back(postValue.toObject());
    }

    // Older/custom servers may omit order for collection-like responses. Keep
    // the payload usable, but never reinterpret this fallback as timeline order.
    if (order.isEmpty()) {
        for (auto it = objects.constBegin(); it != objects.constEnd(); ++it) {
            if (!it->isObject() || seen.contains(it.key())) {
                continue;
            }
            seen.insert(it.key());
            result.posts.push_back(it->toObject());
        }
    }
    const int returnedCount = order.isEmpty()
    ? static_cast<int>(result.posts.size()) : order.size();
result.completeResultSet = perPage > 0 && returnedCount > perPage;
result.hasMore = !result.completeResultSet
    && perPage > 0 && returnedCount >= perPage;
result.success = true;
    return result;
}

QStringList combineContext(const QStringList& before,
                           const QString& targetId,
                           const QStringList& after)
{
    QStringList result;
    result.reserve(before.size() + after.size() + 1);
    QSet<QString> seen;

    const auto append = [&result, &seen](const QString& id) {
        if (id.isEmpty() || seen.contains(id)) {
            return;
        }
        seen.insert(id);
        result.push_back(id);
    };

    for (const QString& id : before) {
        append(id);
    }
    append(targetId);
    for (const QString& id : after) {
        append(id);
    }
    return result;
}

} // namespace

PostRepository::PostRepository(Storage& accountStorage, QObject* parent,
                               ConversationsManager* accountConversations)
    : QObject(parent)
    , storage(accountStorage)
    , conversations(accountConversations)
    , postCache({}, {}, accountStorage.localAccountId())
{
    initializeResidentMemory();
}

PostRepository::~PostRepository()
{
    // QPointer is cleared only by QObject's destructor, after our members.
    // Pending callbacks can own leases and release them during that interval.
    shuttingDown = true;
    realtimeFallback.reset();
    residentSweepTimer.stop();
}

void PostRepository::setBackend(Backend* session)
{
    if (session && &session->getStorage() != &storage)
        return;
    if (backend == session)
        return;
    if (backend)
        disconnect(backend, nullptr, this, nullptr);
    realtimeFallback.reset();
    backend.clear();
    ++sessionGeneration;
    ++postValidationGeneration;
    postValidationQueue.clear();
    postValidationPending.clear();
    postValidationInFlight = 0;
    auto pending = std::move(inFlightGets);
    inFlightGets.clear();
    // Release range gates when the transport disappears. Late replies carry
    // the old generation and cannot consume a replacement request's waiters.
    for (auto& waiters : pending) {
        for (auto& callback : waiters) {
            if (callback)
                callback(QVariant::fromValue(int(QNetworkReply::OperationCanceledError)),
                         {}, {});
        }
    }
    backend = session;
    if (session) {
        realtimeFallback.reset(new RealtimeFallbackService(*session, *this));
        connect(session, &Backend::sessionEnding, this,
                [this, session] { detachBackend(*session); });
        connect(session, &Backend::serverPostBodyObserved, this,
                [this](const QJsonObject& post) { cachePostObject(post); });
        connect(session, &Backend::serverPostBodyInvalidated, this,
                [this](const QString& postId) { invalidateCachedPost(postId); });
        connect(session, &Backend::serverPostReady, this, &PostRepository::deliverServerPost);
        connect(session, &Backend::serverPostEdited, this, &PostRepository::applyServerPostEdit);
        connect(session, &Backend::onNewPost, this,
                &PostRepository::channelPostObserved);
        connect(session, &Backend::onRealtimeRecovered, this,
                &PostRepository::timelineRecoveryRequested);
        connect(session, &Backend::realtimeGapCatalogRecovered, this,
                &PostRepository::validateLeasedPosts);
        // Initial startup is driven by viewport demand. Replacement sessions
        // validate existing sources after the catalog has been reconciled.
        if (sessionGeneration > 1)
            connect(session, &Backend::onAllTeamChannelsPopulated, this,
                    [this] {
                        validateLeasedPosts();
                        emit timelineRecoveryRequested();
                    });
    }
}

void PostRepository::deliverServerPost(const QString& channelId, const QJsonObject& postObject)
{
    BackendChannel* channel = storage.getChannelById(channelId);
    if (!channel || !backend)
        return;

    // Advance timeline edge metadata independently of body admission.
    const uint64_t createAt = postObject.value(QStringLiteral("create_at")).toVariant().toULongLong();
    channel->last_post_at = std::max(channel->last_post_at, createAt);
    const QString rootId = postObject.value(QStringLiteral("root_id")).toString();
    if (rootId.isEmpty())
        channel->last_root_post_at = std::max(channel->last_root_post_at, createAt);

    const QString postId = postObject.value(QStringLiteral("id")).toString();
    if (!postId.isEmpty() && channel->postIdToPost.contains(postId))
        return;

    // A leased thread may remain open even while the parent channel is cold.
    const bool openThreadReply = !rootId.isEmpty() && isPostLeased(channelId, rootId);
    if (!shouldRetainChannelInMemory(channelId) && !openThreadReply) {
        // The existing same-thread notification contract does not require
        // a resident body for cold conversations.
        BackendPost transientPost(postObject, storage);
        emit backend->onNewPost(*channel, transientPost);
        return;
    }

    if (auto* post = channel->addPost(postObject)) {
        emit channel->onNewPost(*post);
        if (backend)
            emit backend->onNewPost(*channel, *post);
    }
}

void PostRepository::applyServerPostEdit(const QString& channelId, const QJsonObject& postObject)
{
    auto* channel = storage.getChannelById(channelId);
    if (!channel)
        return;
    const QString postId = postObject.value(QStringLiteral("id")).toString();
    if (!shouldRetainChannelInMemory(channelId) && !channel->postIdToPost.contains(postId))
        return;
    BackendPost post(postObject, storage);
    channel->editPost(post);
}

void PostRepository::setChannelUpdatesRequested(QObject& consumer, BackendChannel& channel, bool requested,
                                                ChannelHistoryMode mode)
{
    if (!realtimeFallback)
        return;
    if (requested && backend && backend->loggedIn() && &channel.storage == &storage)
        realtimeFallback->watch(consumer, channel, mode);
    else
        realtimeFallback->unwatch(&consumer);
}

bool PostRepository::online() const
{
    return !backend.isNull();
}

void PostRepository::detachBackend(Backend& session)
{
    if (backend == &session)
        setBackend(nullptr);
}

void PostRepository::clear()
{
    setBackend(nullptr);
    ++sessionGeneration;
    channelOpenedAtByAccount.clear();
    residentObservations.clear();
    residentBodies.clear();
    activeBodies.clear();
    postRecoveryFence = 0;
    residentAccountedBytes = 0;
}

PostRepository::CacheAccount PostRepository::currentCacheAccount() const
{
    CacheAccount account;
    const BackendUser* const loginUser = storage.loginUser;
    if (!loginUser || loginUser->id.isEmpty()) {
        return account;
    }

    account.server = storage.serverEndpoint();
    account.userId = loginUser->id;
    if (!account.isValid()) {
        account = CacheAccount {};
    }
    return account;
}

quint64 PostRepository::nextObservationSequence()
{
    ++observationSequence;
    if (observationSequence == 0) {
        ++observationSequence;
    }
    return observationSequence;
}

void PostRepository::cachePosts(const CacheAccount& account,
                                const QJsonObject& postsObject,
                                quint64 sourceObservation)
{
    if (!account.isValid() || postsObject.isEmpty()) {
        return;
    }
    postCache.storePosts(account.server, account.userId, postsObject, sourceObservation);
}

quint64 PostRepository::cachePostObject(const QJsonObject& postObject)
{
    const quint64 sourceObservation = nextObservationSequence();
    const QString postId = postObject.value(QStringLiteral("id")).toString();
    if (postId.isEmpty()) {
        return sourceObservation;
    }

    // This observation is relevant to resident causality even when the channel
    // is outside the disk-admission horizon. A previously dispatched HTTP
    // request must not overwrite a newer WebSocket snapshot in memory. Replies
    // also advance root thread metadata, so fence their root ID conservatively.
    noteResidentObservation(postObject, sourceObservation);

    const QString channelId = postObject.value(QStringLiteral("channel_id")).toString();
    noteResidentSnapshot(postObject, false, sourceObservation);
    if (shouldCacheChannelOnDisk(channelId)) {
        QJsonObject posts;
        posts.insert(postId, postObject);
        cachePosts(currentCacheAccount(), posts, sourceObservation);
    }
    pruneResidentObservations();
    return sourceObservation;
}

quint64 PostRepository::invalidateCachedPost(const QString& postId)
{
    const quint64 sourceObservation = nextObservationSequence();
    if (postId.isEmpty()) {
        return sourceObservation;
    }

    // Delete/reaction events may race an already in-flight REST response. Keep
    // a short-lived resident watermark even if the post is not currently
    // materialized, otherwise that stale response could resurrect it.
    noteResidentPostObservation(postId, sourceObservation);

    const CacheAccount account = currentCacheAccount();
    if (account.isValid()) {
        postCache.removePost(account.server, account.userId, postId, sourceObservation);
    }
    pruneResidentObservations();
    return sourceObservation;
}

void PostRepository::coalescedGet(const QString& path, JsonCallback callback)
{
    if (path.isEmpty() || !backend) {
        if (callback) {
            callback(QVariant::fromValue(static_cast<int>(QNetworkReply::ProtocolInvalidOperationError)),
                     QJsonDocument(), RequestContext {});
        }
        return;
    }

    const CacheAccount cacheAccount = currentCacheAccount();
    const QString requestScope = cacheAccount.isValid()
        ? cacheAccount.server + QChar(0x1f) + cacheAccount.userId
        : storage.serverEndpoint();
    const QString requestKey = requestScope + QChar(0x1f) + path;

    auto existing = inFlightGets.find(requestKey);
    if (existing != inFlightGets.end()) {
        if (callback) {
            existing->push_back(std::move(callback));
        }
        return;
    }

    QList<JsonCallback> callbacks;
    if (callback) {
        callbacks.push_back(std::move(callback));
    }
    inFlightGets.insert(requestKey, std::move(callbacks));

    RequestContext requestContext;
    requestContext.cacheAccount = cacheAccount;
    requestContext.observationSequence = nextObservationSequence();

    qCDebug(lcTimelineRepository).nospace()
        << "GET_START sequence=" << requestContext.observationSequence
        << " path=" << path;

    QElapsedTimer elapsed;
    if (lcTimelineRepository().isDebugEnabled()) elapsed.start();
    QPointer<PostRepository> guard(this);
    NetworkRequest request(backend->networkSession(), path);
    backend->httpTransport().get(request, HttpResponseCallback(
        [guard, requestKey, requestContext, path, elapsed, generation = sessionGeneration](QVariant status, QByteArray data,
                                                 const QNetworkReply& reply) mutable {
            if (!guard || guard->shuttingDown || guard->sessionGeneration != generation) {
                return;
            }

            const QJsonDocument doc = QJsonDocument::fromJson(data);
            const int httpStatus = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            requestContext.httpStatus = httpStatus;

            qCDebug(lcTimelineRepository).nospace()
                << "GET_FINISHED sequence=" << requestContext.observationSequence
                << " path=" << path
                << " networkError=" << status.toInt()
                << " httpStatus=" << httpStatus
                << " jsonObject=" << doc.isObject()
                << " elapsedMs=" << (elapsed.isValid() ? elapsed.elapsed() : 0);
            if ((status.toInt() != QNetworkReply::NoError || !doc.isObject())
                && path.startsWith(QLatin1String("channels/"))
                && path.contains(QLatin1String("/posts"))) {
                qCWarning(lcTimelineRepository).nospace()
                    << "CHANNEL_GET_FAILED sequence=" << requestContext.observationSequence
                    << " endpoint=" << path.section(QLatin1Char('?'), 0, 0)
                    << " networkError=" << status.toInt()
                    << " httpStatus=" << httpStatus
                    << " jsonObject=" << doc.isObject();
            }

            // Remove before fan-out: a callback may synchronously request the
            // same URL again and that must start a fresh request rather than join
            // an already completed transaction. Every joined callback receives
            // the observation sequence of the actual HTTP request, not the time
            // at which that logical caller joined it.
            QList<JsonCallback> waiting = guard->inFlightGets.take(requestKey);
            for (JsonCallback& cb : waiting) {
                if (cb) {
                    cb(status, doc, requestContext);
                }
            }
        }));
}

void PostRepository::loadFlaggedPosts(int page, int perPage, CollectionCallback callback)
{
    const int safePage = std::max(0, page);
    const int safePerPage = std::max(1, perPage);
    const QString userId = storage.loginUser ? storage.loginUser->id : QString();
    if (userId.isEmpty()) {
        if (callback) {
            callback(CollectionPage {});
        }
        return;
    }

    const QString path = QStringLiteral("users/") + userId
        + QStringLiteral("/posts/flagged?page=") + QString::number(safePage)
        + QStringLiteral("&per_page=") + QString::number(safePerPage);
    coalescedGet(path,
        [safePerPage, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc, const RequestContext&) mutable {
            if (callback) {
                callback(collectionPageFromDocument(status, doc, safePerPage));
            }
        });
}

void PostRepository::searchPosts(const QString& teamId,
                                 const QString& terms,
                                 int page,
                                 int perPage,
                                 CollectionCallback callback)
{
    if (!backend) {
        if (callback) callback(CollectionPage{});
        return;
    }
    const QString query = terms.trimmed();
    if (query.isEmpty()) {
        if (callback) {
            CollectionPage empty;
            empty.success = true;
            callback(empty);
        }
        return;
    }

    const int safePage = std::max(0, page);
    const int safePerPage = std::max(1, perPage);
    const QString path = teamId.isEmpty()
        ? QStringLiteral("posts/search")
        : QStringLiteral("teams/") + teamId + QStringLiteral("/posts/search");

    QJsonObject body {
        {QStringLiteral("terms"), query},
        {QStringLiteral("is_or_search"), false},
        {QStringLiteral("time_zone_offset"), QDateTime::currentDateTime().offsetFromUtc()},
        {QStringLiteral("page"), safePage},
        {QStringLiteral("per_page"), safePerPage},
    };

    NetworkRequest request(backend->networkSession(), path);
    backend->httpTransport().post(request, QByteArrayCreator(body), HttpResponseCallback(
        [guard = QPointer<PostRepository>(this), generation = sessionGeneration,
         safePerPage, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc) mutable {
            if (!guard || guard->sessionGeneration != generation)
                return;
            if (callback) {
                auto result = collectionPageFromDocument(status, doc, safePerPage);
                sortSearchPage(result.posts);
                callback(result);
            }
        }));
}

void PostRepository::storeConfirmedTail(const QString& channelId, const QString& rootId,
                                        const QStringList& ids, ChannelHistoryMode mode)
{
    const auto account = currentCacheAccount();
    if (!account.isValid() || ids.isEmpty()) return;
    if (rootId.isEmpty())
        postCache.storeChannelTailWindow(account.server, account.userId, channelId, ids, mode);
    else
        postCache.storeThreadTailWindow(account.server, account.userId, channelId, rootId, ids);
}

void PostRepository::activityWindow(const QString& channelId, QJsonObject write,
                                    std::function<void(QJsonObject)> read)
{
    const auto account = currentCacheAccount();
    if (!account.isValid()) return;
    QPointer<PostRepository> guard(this);
    postCache.activityWindow(account.server, account.userId, channelId, write,
        [guard, read, generation = sessionGeneration](QJsonObject result) {
            if (guard && generation == guard->sessionGeneration && read) read(result);
        });
}

void PostRepository::loadPost(const QString& postId, PostCallback callback, bool cacheOnly,
                              std::function<void()> settled)
{
    if (postId.isEmpty()) {
        if (callback) {
            callback(PostResult {});
        }
        if (settled) settled();
        return;
    }

    const CacheAccount cacheAccount = currentCacheAccount();
    const quint64 cacheReadObservation = nextObservationSequence();
    auto state = std::make_shared<DirectPostState>();
    state->callback = std::move(callback);
    state->settled = std::move(settled);
    QPointer<PostRepository> guard(this);

    const auto deliverSuccess = [state](const PostResult& result) {
        if (!state->delivered && result.success && state->callback) {
            state->delivered = true;
            state->callback(result);
        }
    };
    const auto finishIfReady = [state, postId] {
        if (!state->cacheDone || !state->httpDone) return;
        if (!state->delivered) {
            state->delivered = true;
            if (state->callback) {
                PostResult result;
                result.postId = postId;
                state->callback(result);
            }
        }
        if (auto finish = std::move(state->settled)) finish();
    };

    state->httpDone = cacheOnly;
    if (cacheAccount.isValid()) {
        postCache.loadPost(
            cacheAccount.server, cacheAccount.userId, postId,
            [guard, state, postId, cacheReadObservation, generation = sessionGeneration,
             deliverSuccess, finishIfReady](QJsonObject postObject) mutable {
                state->cacheDone = true;
                if (!guard || guard->sessionGeneration != generation || postObject.isEmpty()) {
                    finishIfReady();
                    return;
                }

                PostResult result;
                result.postId = postId;
                result.channelId = postObject.value(QStringLiteral("channel_id")).toString();
                result.rootId = postObject.value(QStringLiteral("root_id")).toString();
                BackendChannel* channel = guard->storage.getChannelById(
                    result.channelId);
                if (channel) {
                    // Cached data is deliberately weaker than resident/server
                    // data. It may fill an absent identity, but never refresh an
                    // already resident post. A mutation observed after this read
                    // started also vetoes the cached insertion.
                    if (!channel->postIdToPost.contains(postId)) {
                        const auto watermark = guard->residentObservations.constFind(postId);
                        if (watermark == guard->residentObservations.cend()
                            || watermark->sequence <= cacheReadObservation) {
                            QJsonObject posts;
                            posts.insert(postId, postObject);
                            guard->ingestCached(*channel, posts, cacheReadObservation, true);
                        }
                    }
                    result.success = channel->postIdToPost.contains(postId);
                }
                deliverSuccess(result);
                finishIfReady();
            });
    } else {
        state->cacheDone = true;
    }

    if (cacheOnly) {
        finishIfReady();
        return;
    }
    // Normal direct lookups validate even after a fast cache hit. This keeps
    // request coalescing and carries the physical request's observation sequence.
    coalescedGet(QStringLiteral("posts/") + postId,
        [guard, state, postId, deliverSuccess, finishIfReady](
            QVariant status, const QJsonDocument& doc,
            const RequestContext& requestContext) mutable {
            state->httpDone = true;
            PostResult result;
            result.postId = postId;
            if (!guard || status.toInt() != QNetworkReply::NoError || !doc.isObject()) {
                finishIfReady();
                return;
            }

            const QJsonObject postObject = doc.object();
            result.channelId = postObject.value(QStringLiteral("channel_id")).toString();
            result.rootId = postObject.value(QStringLiteral("root_id")).toString();

            QJsonObject posts;
            posts.insert(postId, postObject);
            guard->cachePosts(requestContext.cacheAccount, posts,
                              requestContext.observationSequence);

            BackendChannel* channel = guard->storage.getChannelById(result.channelId);
            if (channel) {
                guard->ingest(*channel, posts, requestContext.observationSequence, true);
                result.success = channel->postIdToPost.contains(postId);
            }

            deliverSuccess(result);
            finishIfReady();
        });
}

std::uint64_t channelHistoryEdge(const BackendChannel& channel, ChannelHistoryMode mode)
{
    return mode == ChannelHistoryMode::Inline ? channel.last_post_at : channel.last_root_post_at;
}

static QString channelHistoryQuery(ChannelHistoryMode mode)
{
    return mode == ChannelHistoryMode::Inline
        ? QStringLiteral("&skipFetchThreads=true&collapsedThreads=false")
        : QStringLiteral("&skipFetchThreads=true&collapsedThreads=true");
}

QStringList PostRepository::channelHistoryOrder(const QJsonObject& posts, ChannelHistoryMode mode)
{
    return mode == ChannelHistoryMode::Inline ? PostRepository::allChronologicalOrder(posts)
                                              : PostRepository::chronologicalOrder(posts);
}

// The posts map may also supply a starter outside the requested page. Keep
// its body for previews, but only ordered IDs establish channel positions.
static QJsonObject channelPagePosts(const QJsonObject& response, ChannelHistoryMode mode)
{
    const auto posts = response.value(QStringLiteral("posts")).toObject();
    if (mode == ChannelHistoryMode::Collapsed) return posts;

    const auto order = response.value(QStringLiteral("order")).toArray();
    if (order.isEmpty() || order.size() == posts.size()) return posts;

    QJsonObject page;
    for (const QJsonValue& value : order) {
        const QString id = value.toString();
        const QJsonValue body = posts.value(id);
        if (body.isObject()) page.insert(id, body);
    }
    return page;
}

void PostRepository::loadCachedChannelTail(BackendChannel& channel,
                                               int limit,
                                               PageCallback callback, ChannelHistoryMode mode)
{
    Page miss;
    const int safeLimit = std::max(1, limit);
    const CacheAccount account = currentCacheAccount();
    if (!account.isValid() || channel.id.isEmpty()) {
        if (callback) {
            callback(miss);
        }
        return;
    }

    const quint64 readObservation = nextObservationSequence();
    QPointer<PostRepository> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    const QString channelId = channel.id;
    QElapsedTimer elapsed;
    if (lcTimelineRepository().isDebugEnabled()) elapsed.start();
    postCache.loadChannelTailWindow(
        account.server, account.userId, channelId, safeLimit,
        [guard, mode, channelGuard, account, channelId, readObservation, elapsed, generation = sessionGeneration,
         callback = std::move(callback)](QJsonObject posts) mutable {
            qCDebug(lcTimelineRepository) << "CACHE_TAIL_RESULT" << channelId
                << "count=" << posts.size() << "elapsedMs=" << (elapsed.isValid() ? elapsed.elapsed() : 0);
            Page result;
            if (!guard || guard->sessionGeneration != generation || !channelGuard || posts.isEmpty()) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            const CacheAccount current = guard->currentCacheAccount();
            if (!current.isValid() || current.server != account.server
                || current.userId != account.userId || channelGuard->id != channelId) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            guard->ingestCached(*channelGuard, posts, readObservation, true);
            const QStringList ordered = channelHistoryOrder(posts, mode);
            for (const QString& id : ordered) {
                BackendPost* post = channelGuard->postIdToPost.value(id, nullptr);
                if (post && post->channel_id == channelId
                    && (mode == ChannelHistoryMode::Inline || (post->root_id.isEmpty() && !post->hidden))) {
                    result.postIds.push_back(id);
                }
            }
            result.success = !result.postIds.isEmpty();
            if (callback) {
                callback(result);
            }
        }, mode);
}

void PostRepository::loadChannelPage(BackendChannel& channel,
                                     int page,
                                     int perPage,
                                     PageCallback callback, ChannelHistoryMode mode)
{
    const int safePage = std::max(0, page);
    const int safePerPage = std::max(1, perPage);
    const QString path = QStringLiteral("channels/") + channel.id
        + QStringLiteral("/posts?page=") + QString::number(safePage)
        + QStringLiteral("&per_page=") + QString::number(safePerPage)
        + channelHistoryQuery(mode);

    QPointer<PostRepository> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    coalescedGet(path,
        [guard, channelGuard, mode, safePage, safePerPage, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc,
            const RequestContext& requestContext) mutable {
            Page result;
            result.success = status.toInt() == QNetworkReply::NoError && doc.isObject();
            if (!result.success || !guard) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            const QJsonObject root = doc.object();
            const QJsonObject posts = root.value(QStringLiteral("posts")).toObject();
            guard->cachePosts(requestContext.cacheAccount, posts,
                              requestContext.observationSequence);
            if (!channelGuard) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            guard->ingest(*channelGuard, posts, requestContext.observationSequence);
            result.postIds = channelHistoryOrder(channelPagePosts(root, mode), mode);
            if (safePage == 0
                && requestContext.cacheAccount.isValid()) {
                guard->postCache.storeChannelTailWindow(
                    requestContext.cacheAccount.server,
                    requestContext.cacheAccount.userId,
                    channelGuard->id, result.postIds,
                    mode);
            }
            result.prevPostId = root.value(QStringLiteral("prev_post_id")).toString();
            result.hasNextKnown = root.contains(QStringLiteral("prev_post_id"));
            result.hasNext = !result.prevPostId.isEmpty();
            result.nextPostId = root.value(QStringLiteral("next_post_id")).toString();
            if (callback) {
                callback(result);
            }
        });
}

void PostRepository::loadActivityBefore(BackendChannel& channel, const QString& cursor, int count,
                                        std::function<void(const ActivityPage&)> callback)
{
    const auto mode = ChannelHistoryMode::Inline;
    const QString path = QStringLiteral("channels/") + channel.id + QStringLiteral("/posts?before=")
        + cursor + QStringLiteral("&per_page=") + QString::number(count) + channelHistoryQuery(mode);
    coalescedGet(path, [guard = QPointer<PostRepository>(this), c = QPointer<BackendChannel>(&channel),
                        cursor, callback = std::move(callback), mode](QVariant status, const QJsonDocument& doc,
                                                                     const RequestContext& context) {
        ActivityPage page;
        if (guard && c && status.toInt() == QNetworkReply::NoError && doc.isObject()) {
            const auto response = doc.object();
            const auto posts = response.value("posts").toObject();
            auto ordered = channelHistoryOrder(channelPagePosts(response, mode), mode);
            ordered.removeAll(cursor);
            QJsonObject starters;
            for (auto it = posts.begin(); it != posts.end(); ++it) {
                const auto body = it.value().toObject();
                if (body.value("root_id").toString().isEmpty()) starters.insert(it.key(), body);
            }
            for (const auto& id : ordered) {
                const auto body = posts.value(id).toObject();
                page.roots.insert(id, body.value("root_id").toString());
                page.createAtById.insert(id, body.value("create_at").toVariant().toULongLong());
            }
            page.postIds = ordered;
            page.success = true;
            page.hasNextKnown = response.contains("prev_post_id");
            page.prevPostId = response.value("prev_post_id").toString();
            page.hasNext = !page.prevPostId.isEmpty();
            if (!starters.isEmpty()) {
                guard->cachePosts(context.cacheAccount, starters, context.observationSequence);
                guard->ingest(*c, starters, context.observationSequence, true);
            }
        }
        callback(page);
    });
}

void PostRepository::loadChannelBefore(BackendChannel& channel,
                                       const QString& beforePostId,
                                       int perPage,
                                       PageCallback callback, ChannelHistoryMode mode)
{
    loadChannelCursor(channel, QStringLiteral("before"), beforePostId,
                      perPage, std::move(callback), false, mode);
}

void PostRepository::loadChannelAfter(BackendChannel& channel,
                                      const QString& afterPostId,
                                      int perPage,
                                      PageCallback callback, ChannelHistoryMode mode)
{
    loadChannelCursor(channel, QStringLiteral("after"), afterPostId,
                      perPage, std::move(callback), false, mode);
}

void PostRepository::loadChannelCursor(BackendChannel& channel,
                                       const QString& direction,
                                       const QString& cursorPostId,
                                       int perPage,
                                       PageCallback callback,
                                       bool quietIngest, ChannelHistoryMode mode)
{
    if (cursorPostId.isEmpty()
        || (direction != QLatin1String("before") && direction != QLatin1String("after"))) {
        Page result;
        if (callback) {
            callback(result);
        }
        return;
    }

    const int safePerPage = std::max(1, perPage);
    const QString path = QStringLiteral("channels/") + channel.id
        + QStringLiteral("/posts?") + direction + QLatin1Char('=') + cursorPostId
        + QStringLiteral("&per_page=") + QString::number(safePerPage)
        + channelHistoryQuery(mode);

    QPointer<PostRepository> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    coalescedGet(path,
        [guard, channelGuard, mode, cursorPostId, quietIngest,
         callback = std::move(callback)](QVariant status, const QJsonDocument& doc,
                                          const RequestContext& requestContext) mutable {
            Page result;
            result.success = status.toInt() == QNetworkReply::NoError && doc.isObject();
            if (!result.success || !guard) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            const QJsonObject root = doc.object();
            const QJsonObject posts = root.value(QStringLiteral("posts")).toObject();
            guard->cachePosts(requestContext.cacheAccount, posts,
                              requestContext.observationSequence);
            if (!channelGuard) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            guard->ingest(*channelGuard, posts, requestContext.observationSequence, quietIngest);
            result.postIds = channelHistoryOrder(channelPagePosts(root, mode), mode);
            result.postIds.removeAll(cursorPostId);
            result.prevPostId = root.value(QStringLiteral("prev_post_id")).toString();
            result.nextPostId = root.value(QStringLiteral("next_post_id")).toString();
            if (callback) {
                callback(result);
            }
        });
}

PostRepository::UnreadPostIngest PostRepository::prepareUnreadPostIngest(BackendChannel& channel)
{
    return [guard = QPointer<PostRepository>(this), channelGuard = QPointer<BackendChannel>(&channel),
            generation = sessionGeneration, account = currentCacheAccount(),
            observation = nextObservationSequence()](const QString& postId, const QJsonObject& post) {
        if (!guard || guard->shuttingDown || !guard->backend || guard->sessionGeneration != generation
            || !channelGuard || guard->storage.getChannelById(channelGuard->id) != channelGuard.data()
            || guard->storage.channelMembershipUnconfirmed(channelGuard->id)
            || guard->postRecoveryFence > observation
            || guard->residentObservations.value(postId).sequence > observation)
            return false;

        const auto currentAccount = guard->currentCacheAccount();
        if (account.server != currentAccount.server || account.userId != currentAccount.userId)
            return false;

        // An ID or a partial PostList entry is enough to resolve a cursor, but
        // cannot replace GET /posts/{id}, particularly for root thread promotion.
        const auto rootId = post.value(QStringLiteral("root_id"));
        const auto replies = post.value(QStringLiteral("reply_count")).toInt(-1);
        const auto created = post.value(QStringLiteral("create_at")).toVariant().toULongLong();
        const auto updated = post.value(QStringLiteral("update_at")).toVariant().toULongLong();
        if (postId.isEmpty() || post.value(QStringLiteral("id")).toString() != postId
            || post.value(QStringLiteral("channel_id")).toString() != channelGuard->id
            || post.value(QStringLiteral("user_id")).toString().isEmpty()
            || !post.value(QStringLiteral("message")).isString()
            || !created || !updated || post.value(QStringLiteral("delete_at")).toVariant().toULongLong()
            || !rootId.isString() || (rootId.toString().isEmpty() && replies < 0))
            return false;
        const auto* resident = channelGuard->postIdToPost.value(postId, nullptr);
        if (resident && (resident->isDeleted || resident->create_at != created
                         || resident->update_at > updated || resident->root_id != rootId.toString()))
            return false;

        const QJsonObject posts{{postId, post}};
        guard->cachePosts(account, posts, observation);
        guard->ingest(*channelGuard, posts, observation, true);
        return channelGuard && channelGuard->postIdToPost.contains(postId);
    };
}

void PostRepository::loadChannelAround(BackendChannel& channel,
                                       const QString& postId,
                                       ContextCallback callback,
                                       bool forceContext, int perSide, bool targetAlreadyFetched,
                                       ChannelHistoryMode mode)
{
    if (postId.isEmpty()) {
        if (callback) {
            callback(Context {});
        }
        return;
    }

    if (!forceContext && channel.postIdToPost.contains(postId)) {
        if (callback) {
            Context result;
            result.success = true;
            result.postIds.push_back(postId);
            callback(result);
        }
        return;
    }

    const int limit = perSide > 0 ? std::min(perSide, 100) : ContextFetchPerSide;
    if (mode == ChannelHistoryMode::Inline) {
        loadChannelAroundCursor(channel, postId, limit, std::move(callback), targetAlreadyFetched, mode);
        return;
    }
    // The newest-root timestamp is a hint, not a proof. Confirm the target
    // in an authoritative page-zero response or fall back to cursor navigation.
    const auto* target = channel.postIdToPost.value(postId, nullptr);
    if (perSide > 0 && target && !target->hidden && target->root_id.isEmpty()
        && channel.last_root_post_at != 0 && target->create_at == channel.last_root_post_at) {
        QPointer<PostRepository> guard(this);
        QPointer<BackendChannel> channelGuard(&channel);
        loadChannelPage(channel, 0, limit,
            [guard, channelGuard, postId, limit, targetAlreadyFetched,
             callback = std::move(callback)](const Page& page) mutable {
                if (!guard || !channelGuard) {
                    if (callback) callback(Context{});
                    return;
                }
                if (page.success && page.postIds.contains(postId)) {
                    Context context;
                    context.postIds = page.postIds;
                    context.reachedOldest = page.postIds.size() < limit;
                    context.reachedNewest = true;
                    context.success = true;
                    if (callback) callback(context);
                } else {
                    guard->loadChannelAroundCursor(*channelGuard, postId, limit, std::move(callback),
                                                   targetAlreadyFetched);
                }
            });
        return;
    }
    loadChannelAroundCursor(channel, postId, limit, std::move(callback), targetAlreadyFetched);
}

void PostRepository::loadChannelAroundCursor(BackendChannel& channel, const QString& postId,
                                             int perSide, ContextCallback callback,
                                             bool targetAlreadyFetched, ChannelHistoryMode mode)
{
    auto state = std::make_shared<AroundState>();
    state->channel = &channel;
    state->postId = postId;
    state->callback = std::move(callback);

    const auto finishPart = [state, perSide](bool success) {
        state->failed = state->failed || !success;
        if (--state->pending != 0) {
            return;
        }

        if (state->failed || !state->channel
            || !state->channel->postIdToPost.contains(state->postId)) {
            if (state->callback) {
                state->callback(PostRepository::Context {});
            }
            return;
        }

        Context result;
        result.success = true;
        result.reachedOldest = state->before.postIds.size() < perSide
            || state->before.prevPostId.isEmpty();
        result.reachedNewest = state->after.postIds.size() < perSide
            || state->after.nextPostId.isEmpty();
        result.postIds = combineContext(state->before.postIds,
                                        state->postId,
                                        state->after.postIds);
        if (state->callback) {
            state->callback(result);
        }
    };

    loadChannelCursor(channel, QStringLiteral("before"), postId, perSide,
        [state, finishPart](const Page& page) {
            state->before = page;
            finishPart(page.success);
        },
        true, mode);

    loadChannelCursor(channel, QStringLiteral("after"), postId, perSide,
        [state, finishPart](const Page& page) {
            state->after = page;
            finishPart(page.success);
        },
        true, mode);

    if (targetAlreadyFetched && state->channel && state->channel->postIdToPost.contains(postId)) {
        finishPart(true);
        return;
    }
    loadPost(postId,
        [finishPart](const PostResult& result) {
            finishPart(result.success);
        });
}

void PostRepository::loadThreadPage(BackendChannel& channel,
                                    const QString& rootId,
                                    int perPage,
                                    const QString& fromPost,
                                    uint64_t fromCreateAt,
                                    PageCallback callback)
{
    loadThread(channel, rootId, perPage, fromPost, fromCreateAt,
               QStringLiteral("down"), std::move(callback));
}

void PostRepository::loadThreadBefore(BackendChannel& channel,
                                      const QString& rootId,
                                      const QString& fromPost,
                                      uint64_t fromCreateAt,
                                      int perPage,
                                      PageCallback callback)
{
    loadThread(channel, rootId, perPage, fromPost, fromCreateAt,
               QStringLiteral("up"), std::move(callback));
}

void PostRepository::loadThreadAfter(BackendChannel& channel,
                                     const QString& rootId,
                                     const QString& fromPost,
                                     uint64_t fromCreateAt,
                                     int perPage,
                                     PageCallback callback)
{
    loadThread(channel, rootId, perPage, fromPost, fromCreateAt,
               QStringLiteral("down"), std::move(callback));
}

void PostRepository::loadCachedThreadTail(BackendChannel& channel,
                                              const QString& rootId,
                                              int limit,
                                              PageCallback callback)
{
    Page miss;
    const int safeLimit = std::max(1, limit);
    const CacheAccount account = currentCacheAccount();
    if (!account.isValid() || channel.id.isEmpty() || rootId.isEmpty()) {
        if (callback) {
            callback(miss);
        }
        return;
    }

    const quint64 readObservation = nextObservationSequence();
    QPointer<PostRepository> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    const QString channelId = channel.id;
    postCache.loadThreadTailWindow(
        account.server, account.userId, channelId, rootId, safeLimit,
        [guard, channelGuard, account, channelId, rootId, readObservation, generation = sessionGeneration,
         callback = std::move(callback)](QJsonObject posts) mutable {
            Page result;
            if (!guard || guard->sessionGeneration != generation || !channelGuard || posts.isEmpty()) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            const CacheAccount current = guard->currentCacheAccount();
            if (!current.isValid() || current.server != account.server
                || current.userId != account.userId || channelGuard->id != channelId) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            guard->ingestCached(*channelGuard, posts, readObservation, true);
            const QStringList ordered = chronologicalOrder(posts, rootId);
            for (const QString& id : ordered) {
                const QJsonObject post = posts.value(id).toObject();
                if (post.value(QStringLiteral("channel_id")).toString() == channelId
                    && post.value(QStringLiteral("root_id")).toString() == rootId) {
                    result.postIds.push_back(id);
                }
            }
            result.createAtById = postPageCursorCreateAtById(posts, result.postIds);
            result.success = !result.postIds.isEmpty();
            if (callback) {
                callback(result);
            }
        });
}

void PostRepository::ensureLastReplyTime(BackendChannel& channel, const QString& rootId, uint64_t followedAt)
{
    auto* root = channel.postIdToPost.value(rootId);
    if (!root || root->last_reply_at || root->reply_count <= 0 || root->isDeleted
        || !root->root_id.isEmpty() || root->channel_id != channel.id) return;

    if (followedAt > root->create_at) {
        root->last_reply_at = followedAt;
        emit channel.onThreadSummaryChanged(*root);
        return;
    }

    // A partial history can contain only old replies. Use resident timestamps
    // directly only when all counted replies are present.
    uint64_t newest = 0;
    int count = 0;
    for (const auto& replyId : channel.replyIds(rootId)) {
        const auto* reply = channel.postIdToPost.value(replyId);
        if (!reply || reply->isDeleted || reply->delete_at || reply->root_id != rootId) continue;
        newest = std::max(newest, reply->create_at);
        ++count;
    }
    if (count == root->reply_count && newest) {
        root->last_reply_at = newest;
        emit channel.onThreadSummaryChanged(*root);
        return;
    }

    // Use the read-only descending endpoint. Ingesting a partial starter here
    // could replace its summary or disturb a separately open thread.
    const QPointer<BackendChannel> guard(&channel);
    const auto original = root->weak_from_this();
    loadThreadSearchPage(channel, rootId, {}, 0, 1,
        [guard, original, rootId, replies = root->reply_count](const ThreadSearchPage& page) {
            const auto current = original.lock();
            if (!page.success || !guard || !current || guard->postIdToPost.value(rootId) != current.get()
                || current->isDeleted || current->last_reply_at || current->reply_count != replies) return;
            for (const auto& id : page.postIds) {
                if (!page.messages.contains(id)) continue;
                const auto at = page.createAtById.value(id);
                if (at && at >= current->create_at) {
                    current->last_reply_at = at;
                    emit guard->onThreadSummaryChanged(*current);
                    return;
                }
            }
        });
}

void PostRepository::loadThreadTail(BackendChannel& channel,
                                    const QString& rootId,
                                    int perPage,
                                    PageCallback callback)
{
    // An unbounded descending query is the server's newest boundary. Thread
    // summaries may omit last_reply_at or lag behind replies; using that value
    // as a time cursor can return an empty or historical page instead of tail.
    loadThread(channel, rootId, perPage, QString(), 0,
               QStringLiteral("up"), std::move(callback));
}

void PostRepository::loadThreadFromTime(BackendChannel& channel,
                                        const QString& rootId,
                                        int perPage,
                                        uint64_t fromCreateAt,
                                        PageCallback callback)
{
    loadThread(channel, rootId, perPage, QString(), fromCreateAt,
               QStringLiteral("down"), std::move(callback));
}

QString PostRepository::threadRequestPath(const QString& rootId, int perPage,
                                          const QString& fromPost, uint64_t fromCreateAt,
                                          const QString& direction)
{
    const int safePerPage = std::max(1, perPage);
    QString path = QStringLiteral("posts/") + rootId
        + QStringLiteral("/thread?perPage=") + QString::number(safePerPage)
        + QStringLiteral("&direction=") + direction
        + QStringLiteral("&skipFetchThreads=true&collapsedThreads=true");
    if (!fromPost.isEmpty()) {
        path += QStringLiteral("&fromPost=") + fromPost;
    }
    if (fromCreateAt != 0) {
        path += QStringLiteral("&fromCreateAt=") + QString::number(fromCreateAt);
    }

    return path;
}

void PostRepository::loadThreadSearchPage(BackendChannel& channel, const QString& rootId,
                                          const QString& beforePost, uint64_t beforeCreateAt,
                                          int perPage, ThreadSearchCallback callback)
{
    const auto path = threadRequestPath(rootId, perPage, beforePost, beforeCreateAt, QStringLiteral("up"));
    coalescedGet(path, [channelId = channel.id, rootId, beforePost,
                        callback = std::move(callback)](QVariant status, const QJsonDocument& doc,
                                                         const RequestContext&) {
        const auto object = doc.object();
        const auto posts = object.value(QStringLiteral("posts"));
        ThreadSearchPage page;
        if (status.toInt() != QNetworkReply::NoError || !posts.isObject()) {
            callback(page);
            return;
        }

        const auto bodies = posts.toObject();
        page.postIds = sortedPostIds(bodies, [&rootId](const QString&, const QString& postRoot) {
            return postRoot == rootId;
        });
        page.postIds.removeAll(beforePost);
        page.createAtById = postPageCursorCreateAtById(bodies, page.postIds);
        for (const auto& id : page.postIds) {
            const auto body = bodies.value(id).toObject();
            if (body.value(QStringLiteral("channel_id")).toString() == channelId
                && body.value(QStringLiteral("delete_at")).toVariant().toULongLong() == 0)
                page.messages.insert(id, body.value(QStringLiteral("message")).toString());
        }
        const auto root = bodies.value(rootId).toObject();
        const bool validRoot = root.value(QStringLiteral("channel_id")).toString() == channelId
            && root.value(QStringLiteral("root_id")).toString().isEmpty();
        if (validRoot && root.value(QStringLiteral("delete_at")).toVariant().toULongLong() == 0) {
            page.messages.insert(rootId, root.value(QStringLiteral("message")).toString());
        }
        const auto hasNext = object.value(QStringLiteral("has_next"));
        page.hasMore = hasNext.isBool() ? hasNext.toBool() : !page.postIds.isEmpty();
        page.success = !beforePost.isEmpty() || validRoot;
        callback(page);
    });
}

void PostRepository::loadThread(BackendChannel& channel,
                                const QString& rootId,
                                int perPage,
                                const QString& fromPost,
                                uint64_t fromCreateAt,
                                const QString& direction,
                                PageCallback callback)
{
    if (rootId.isEmpty()) {
        Page result;
        if (callback) {
            callback(result);
        }
        return;
    }

    uint64_t effectiveFromCreateAt = fromCreateAt;
    if (!fromPost.isEmpty() && effectiveFromCreateAt == 0) {
        BackendPost* cursor = channel.postIdToPost.value(fromPost, nullptr);
        if (!cursor) {
            Page result;
            if (callback) {
                callback(result);
            }
            return;
        }
        effectiveFromCreateAt = cursor->create_at;
    }

    const QString safeDirection = direction == QLatin1String("up")
        ? QStringLiteral("up") : QStringLiteral("down");
    const QString path = threadRequestPath(rootId, perPage, fromPost, effectiveFromCreateAt, safeDirection);

    const bool initialPage = safeDirection == QLatin1String("down")
        && fromPost.isEmpty() && effectiveFromCreateAt == 0;
    const bool tailPage = safeDirection == QLatin1String("up") && fromPost.isEmpty();
    QPointer<PostRepository> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    coalescedGet(path,
        [guard, channelGuard, rootId, fromPost, initialPage, tailPage,
         callback = std::move(callback)](QVariant status, const QJsonDocument& doc,
                                          const RequestContext& requestContext) mutable {
            Page result;
            result.success = status.toInt() == QNetworkReply::NoError && doc.isObject();
            if (!result.success || !guard) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            const QJsonObject root = doc.object();
            const QJsonObject posts = root.value(QStringLiteral("posts")).toObject();
            guard->cachePosts(requestContext.cacheAccount, posts,
                              requestContext.observationSequence);
            if (!channelGuard) {
                if (callback) {
                    callback(result);
                }
                return;
            }

            guard->ingest(*channelGuard, posts, requestContext.observationSequence);
            result.postIds = chronologicalOrder(posts, rootId);
            if (!initialPage) {
                result.postIds.removeAll(rootId);
            }
            if (!fromPost.isEmpty()) {
                result.postIds.removeAll(fromPost);
            }
            result.createAtById = postPageCursorCreateAtById(posts, result.postIds);
            result.prevPostId = root.value(QStringLiteral("prev_post_id")).toString();
            result.nextPostId = root.value(QStringLiteral("next_post_id")).toString();
            result.hasNext = root.value(QStringLiteral("has_next")).toBool();
            result.hasNextKnown = root.value(QStringLiteral("has_next")).isBool();

            const bool initialReachedNewest = initialPage && !result.hasNext
                && result.nextPostId.isEmpty();
            if ((tailPage || initialReachedNewest)
                && requestContext.cacheAccount.isValid()) {
                QStringList tailIds = chronologicalOrder(posts, rootId);
                tailIds.removeAll(rootId);
                guard->postCache.storeThreadTailWindow(
                    requestContext.cacheAccount.server,
                    requestContext.cacheAccount.userId,
                    channelGuard->id, rootId, tailIds);
            }
            if (callback) {
                callback(result);
            }
        });
}

QStringList PostRepository::chronologicalOrder(const QJsonObject& postsObject,
                                                const QString& rootId)
{
    if (rootId.isEmpty()) {
        return sortedPostIds(postsObject, [](const QString&, const QString& postRootId) {
            return postRootId.isEmpty();
        });
    }

    return sortedPostIds(postsObject, [&rootId](const QString& id, const QString& postRootId) {
        return id == rootId || postRootId == rootId;
    });
}

QStringList PostRepository::allChronologicalOrder(const QJsonObject& postsObject)
{
    return sortedPostIds(postsObject, {});
}

void PostRepository::ingest(BackendChannel& channel,
                            const QJsonObject& postsObject,
                            quint64 sourceObservation,
                            bool quiet)
{
    QJsonObject acceptedPosts;
    for (auto it = postsObject.constBegin(); it != postsObject.constEnd(); ++it) {
        if (!it->isObject()) {
            continue;
        }
        const QJsonObject postObject = it->toObject();
        const QString postId = postObject.value(QStringLiteral("id")).toString(it.key());
        if (postId.isEmpty()) {
            continue;
        }

        const auto watermark = residentObservations.constFind(postId);
        if (sourceObservation != 0 && watermark != residentObservations.cend()
            && watermark->sequence > sourceObservation) {
            // A WebSocket/newer REST observation happened after this physical
            // request was dispatched. Its older payload may still warm SQLite
            // through the cache worker's independent fence, but has no resident
            // authority.
            continue;
        }
        acceptedPosts.insert(postId, postObject);
    }

    if (acceptedPosts.isEmpty()) {
        pruneResidentObservations();
        return;
    }

    // Mark before mutation. Other callbacks from the same coalesced physical
    // request carry the same sequence and remain admissible; older requests do
    // not. Reply snapshots fence their roots because mergePostContext may update
    // root thread metadata while ingesting the reply.
    for (auto it = acceptedPosts.constBegin(); it != acceptedPosts.constEnd(); ++it) {
        noteResidentObservation(it->toObject(), sourceObservation);
    }

    const QStringList chronological = allChronologicalOrder(acceptedPosts);
    QJsonArray newestFirst;
    for (int i = chronological.size() - 1; i >= 0; --i) {
        newestFirst.push_back(chronological.at(i));
    }

    // Navigation and single-post loads do not announce historical inserts as
    // timeline additions. Authoritative edits to already resident objects
    // must nevertheless reach every presentation of that object.
    channel.mergePostContext(newestFirst, acceptedPosts, !quiet);
    for (auto it = acceptedPosts.constBegin(); it != acceptedPosts.constEnd(); ++it) {
        noteResidentSnapshot(it->toObject(), true, sourceObservation);
    }
    pruneResidentObservations();
}

void PostRepository::ingestCached(BackendChannel& channel,
                                  const QJsonObject& postsObject,
                                  quint64 readObservation,
                                  bool quiet)
{
    QJsonObject acceptedPosts;
    for (auto it = postsObject.constBegin(); it != postsObject.constEnd(); ++it) {
        if (!it->isObject()) {
            continue;
        }
        const QJsonObject postObject = it->toObject();
        const QString postId = postObject.value(QStringLiteral("id")).toString(it.key());
        if (postId.isEmpty() || channel.postIdToPost.contains(postId)) {
            continue;
        }
        const auto watermark = residentObservations.constFind(postId);
        if (watermark != residentObservations.cend()
            && watermark->sequence > readObservation) {
            continue;
        }
        acceptedPosts.insert(postId, postObject);
    }

    if (acceptedPosts.isEmpty()) {
        return;
    }

    const QStringList newlyResident = acceptedPosts.keys();
    const QStringList chronological = allChronologicalOrder(acceptedPosts);
    QJsonArray newestFirst;
    for (int i = chronological.size() - 1; i >= 0; --i) {
        newestFirst.push_back(chronological.at(i));
    }
    if (quiet) {
        {
            const QSignalBlocker blocker(&channel);
            channel.mergePostContext(newestFirst, acceptedPosts);
        }
        for (const QString& postId : newlyResident) {
            channel.notifyPostBodyAvailable(postId);
        }
    } else {
        channel.mergePostContext(newestFirst, acceptedPosts);
    }
    for (auto it = acceptedPosts.constBegin(); it != acceptedPosts.constEnd(); ++it) {
        noteResidentSnapshot(it->toObject(), true);
    }
}

void PostRepository::noteResidentObservation(const QJsonObject& postObject,
                                               quint64 observation)
{
    if (observation == 0) {
        return;
    }
    const QString postId = postObject.value(QStringLiteral("id")).toString();
    noteResidentPostObservation(postId, observation);

    const QString rootId = postObject.value(QStringLiteral("root_id")).toString();
    if (!rootId.isEmpty()) {
        noteResidentPostObservation(rootId, observation);
    }
}

void PostRepository::noteResidentPostObservation(const QString& postId,
                                                  quint64 observation)
{
    if (postId.isEmpty() || observation == 0) {
        return;
    }
    ResidentObservation& current = residentObservations[postId];
    current.sequence = std::max(current.sequence, observation);
    current.touchedAt = QDateTime::currentMSecsSinceEpoch();
}

void PostRepository::pruneResidentObservations()
{
    if (residentObservations.size() <= ResidentObservationPruneThreshold) {
        return;
    }

    // These watermarks only protect against older in-flight network work; they
    // are not persistent freshness metadata. One hour is deliberately far
    // beyond a normal HTTP request lifetime while bounding busy-session memory.
    const qint64 cutoff = QDateTime::currentMSecsSinceEpoch()
        - ResidentObservationLifetimeMs;
    for (auto it = residentObservations.begin(); it != residentObservations.end();) {
        if (it->touchedAt < cutoff) {
            it = residentObservations.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace Mattermost
