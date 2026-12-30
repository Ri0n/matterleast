#include "PostCacheService.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QDateTime>
#include <QDir>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QThreadPool>

#include "PostCacheStore.h"
#include "LocalContentKeyStore.h"
#include "LocalMessageCrypto.h"
#include <QFile>
#include "Settings.h"
#include "options/MLOptions.h"

namespace Mattermost {
namespace {

constexpr int InvalidationWatermarkPruneThreshold = 4096;
constexpr qint64 InvalidationWatermarkLifetimeMs = 60LL * 60 * 1000;
constexpr qint64 MiB = 1024LL * 1024;

QThreadPool& dormantAccountCleanup()
{
    static QThreadPool pool;
    return pool;
}

QString defaultDatabasePath(bool removeObsolete = true)
{
    const QDir cacheRoot(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    const auto databasePath = cacheRoot.filePath(QStringLiteral("post-cache/posts-encrypted-v3.sqlite3"));
    if (!removeObsolete)
        return databasePath;
    // Dispose of the old plaintext cache; this cache is never authoritative.
    // The new filename also ensures the old payload format is never re-used.
    for (const auto* filename : {"posts.sqlite3", "posts-encrypted-v1.sqlite3", "posts-encrypted-v2.sqlite3"}) {
        const QString path = cacheRoot.filePath(QStringLiteral("post-cache/") + QLatin1String(filename));
        QFile::remove(path);
        QFile::remove(path + QStringLiteral("-wal"));
        QFile::remove(path + QStringLiteral("-shm"));
    }
    return databasePath;
}

int optionInt(const char* name, int defaultValue)
{
    return MLOptions::instance()
        ->optionObject<int>(name, defaultValue)
        ->value().toInt();
}

PostCacheStore::Limits configuredLimits()
{
    PostCacheStore::Limits limits;
    limits.maxBytes = std::max<qint64>(
        MiB,
        static_cast<qint64>(optionInt(
            POST_CACHE_DISK_MAX_MB, POST_CACHE_DISK_MAX_MB_DEFAULT)) * MiB);
    limits.maxPosts = std::max(
        1,
        optionInt(POST_CACHE_DISK_MAX_POSTS,
                  POST_CACHE_DISK_MAX_POSTS_DEFAULT));
    limits.maxPostsPerThread = std::max(
        1,
        optionInt(POST_CACHE_DISK_MAX_THREAD_REPLIES,
                  POST_CACHE_DISK_MAX_THREAD_REPLIES_DEFAULT));
    limits.maxChannelIdleMs = std::max<qint64>(
        60LL * 60 * 1000,
        static_cast<qint64>(optionInt(
            POST_CACHE_DISK_CHANNEL_IDLE_HOURS,
            POST_CACHE_DISK_CHANNEL_IDLE_HOURS_DEFAULT))
            * 60LL * 60 * 1000);
    limits.maintenanceIntervalMs = std::max(
        60 * 1000,
        optionInt(POST_CACHE_DISK_MAINTENANCE_MINUTES,
                  POST_CACHE_DISK_MAINTENANCE_MINUTES_DEFAULT)
            * 60 * 1000);
    return limits;
}

QString normalizedServer(QString server)
{
    server = server.trimmed();
    while (server.endsWith(QLatin1Char('/'))) {
        server.chop(1);
    }
    return server;
}

QString watermarkKey(const QString& server, const QString& userId, const QString& postId)
{
    return normalizedServer(server) + QLatin1Char('\x1f') + userId.trimmed()
        + QLatin1Char('\x1f') + postId;
}

} // namespace

class PostCacheWorker final : public QObject
{
public:
    PostCacheWorker(QString path, PostCacheStore::Limits configuredLimits, QString accountId)
        : databasePath(std::move(path))
        , localAccountId(std::move(accountId))
        , limits(std::move(configuredLimits))
    {
    }

    void forgetAccount(const QString& accountId, const QString& server, const QString& userId)
    {
        if (accountId != localAccountId)
            return;
        store.reset();
        invalidationWatermarks.clear();
        PostCacheStore::forgetAccount(databasePath, localAccountId, server, userId);
    }

    void setEncryptionKey(const QByteArray& key)
    {
        if (key.size() == LocalMessageCrypto::KeyBytes) _encryptionKey = key;
    }

    void recordChannelOpened(const QString& server,
                             const QString& userId,
                             const QString& channelId,
                             qint64 openedAt)
    {
        if (channelId.isEmpty() || !selectAccount(server, userId)) {
            return;
        }
        store->recordChannelOpened(channelId, openedAt);
    }

    void storePosts(const QString& server,
                    const QString& userId,
                    const QJsonObject& postsObject,
                    quint64 observationSequence)
    {
        if (postsObject.isEmpty()) {
            return;
        }

        QJsonObject eligiblePosts;
        for (auto it = postsObject.constBegin(); it != postsObject.constEnd(); ++it) {
            if (!it->isObject()) {
                continue;
            }
            const QJsonObject postObject = it->toObject();
            const QString postId = postObject.value(QStringLiteral("id")).toString(it.key());
            if (postId.isEmpty()) {
                continue;
            }

            const auto watermark = invalidationWatermarks.constFind(
                watermarkKey(server, userId, postId));
            if (watermark != invalidationWatermarks.cend()
                && watermark->observationSequence >= observationSequence) {
                // A delete/reaction event observed after this REST request was
                // dispatched makes its eventual response stale for this post.
                continue;
            }
            eligiblePosts.insert(postId, postObject);
        }

        if (eligiblePosts.isEmpty() || !selectAccount(server, userId)) {
            pruneInvalidationWatermarks();
            return;
        }
        store->storePosts(eligiblePosts);
        pruneInvalidationWatermarks();
    }

    void removePost(const QString& server,
                    const QString& userId,
                    const QString& postId,
                    quint64 observationSequence)
    {
        if (postId.isEmpty()) {
            return;
        }

        const QString key = watermarkKey(server, userId, postId);
        InvalidationWatermark& watermark = invalidationWatermarks[key];
        watermark.observationSequence = std::max(watermark.observationSequence,
                                                 observationSequence);
        watermark.createdAt = QDateTime::currentMSecsSinceEpoch();

        if (selectAccount(server, userId)) {
            store->removePost(postId);
        }
        pruneInvalidationWatermarks();
    }

    void updateAttachmentMetadata(const QString& server, const QString& userId,
                                  const QString& fileId, const QJsonObject& changes)
    {
        if (selectAccount(server, userId))
            store->updateAttachmentMetadata(fileId, changes);
    }

    QJsonObject loadAttachmentMetadata(const QString& server, const QString& userId,
                                       const QString& fileId)
    {
        return selectAccount(server, userId) ? store->loadAttachmentMetadata(fileId) : QJsonObject();
    }

    QJsonObject loadPost(const QString& server,
                         const QString& userId,
                         const QString& postId)
    {
        if (postId.isEmpty() || !selectAccount(server, userId)) {
            return {};
        }

        // PostCacheStore uses one posts-object shape for all read queries,
        // including a direct lookup: { postId: rawPost }. The service-level
        // direct API intentionally unwraps that container so callers cannot
        // accidentally treat the key wrapper as Mattermost post JSON.
        const QJsonObject posts = store->loadPost(postId);
        const auto post = posts.constFind(postId);
        return post != posts.constEnd() && post->isObject() ? post->toObject()
                                                            : QJsonObject {};
    }

    QJsonObject loadLatestChannelRoots(const QString& server,
                                       const QString& userId,
                                       const QString& channelId,
                                       int limit)
    {
        if (channelId.isEmpty() || limit <= 0 || !selectAccount(server, userId)) {
            return {};
        }
        return store->loadLatestChannelRoots(channelId, limit);
    }

    QJsonObject loadThread(const QString& server,
                           const QString& userId,
                           const QString& channelId,
                           const QString& rootId,
                           int limit)
    {
        if (channelId.isEmpty() || rootId.isEmpty() || limit <= 0
            || !selectAccount(server, userId)) {
            return {};
        }
        return store->loadThread(channelId, rootId, limit);
    }

    QJsonObject activityWindow(const QString& server, const QString& userId,
                               const QString& channelId, const QJsonObject& write)
    {
        if (!selectAccount(server, userId)) return {};
        if (write.isEmpty()) return store->loadActivity(channelId);
        store->storeActivity(channelId, write);
        return {};
    }

    void storeTailWindow(const QString& server,
                         const QString& userId,
                         const QString& channelId,
                         const QString& rootId,
                         const QStringList& chronologicalPostIds, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed)
    {
        if (channelId.isEmpty() || !selectAccount(server, userId)) {
            return;
        }
        store->storeTailWindow(channelId, rootId, chronologicalPostIds, mode);
    }

    QJsonObject loadTailWindow(const QString& server,
                               const QString& userId,
                               const QString& channelId,
                               const QString& rootId,
                               int limit, ChannelHistoryMode mode = ChannelHistoryMode::Collapsed)
    {
        if (channelId.isEmpty() || limit <= 0 || !selectAccount(server, userId)) {
            return {};
        }
        return store->loadTailWindow(channelId, rootId, limit, mode);
    }

    void setLimits(PostCacheStore::Limits newLimits)
    {
        limits = std::move(newLimits);
        if (store) {
            store->setLimits(limits);
        }
    }

    void shutdown()
    {
        if (store) {
            store->maintenance();
            store.reset();
        }
        invalidationWatermarks.clear();
    }

private:
    struct InvalidationWatermark {
        quint64 observationSequence = 0;
        qint64 createdAt = 0;
    };

    bool selectAccount(const QString& server, const QString& userId)
    {
        if (server.trimmed().isEmpty() || userId.trimmed().isEmpty()
            || _encryptionKey.size() != LocalMessageCrypto::KeyBytes) {
            return false;
        }
        if (!store) {
            // A previously dormant account may have been reassigned just
            // before this worker was created. Never race its pending deletion.
            dormantAccountCleanup().waitForDone();
            store = std::make_unique<PostCacheStore>(databasePath);
            store->setEncryptionKey(_encryptionKey);
            store->setLimits(limits);
            if (!store->open()) {
                store.reset();
                return false;
            }
        }
        return store->setAccount(server, userId, localAccountId);
    }

    void pruneInvalidationWatermarks()
    {
        if (invalidationWatermarks.size() <= InvalidationWatermarkPruneThreshold) {
            return;
        }

        const qint64 cutoff = QDateTime::currentMSecsSinceEpoch()
            - InvalidationWatermarkLifetimeMs;
        for (auto it = invalidationWatermarks.begin(); it != invalidationWatermarks.end();) {
            if (it->createdAt < cutoff) {
                it = invalidationWatermarks.erase(it);
            } else {
                ++it;
            }
        }
    }

    QString databasePath;
    const QString localAccountId;
    QByteArray _encryptionKey;
    PostCacheStore::Limits limits;
    std::unique_ptr<PostCacheStore> store;
    QHash<QString, InvalidationWatermark> invalidationWatermarks;
};

PostCacheService::PostCacheService(QString databasePath, QByteArray testKey, QString localAccountId)
{
    if (databasePath.isEmpty())
        databasePath = defaultDatabasePath();
    workerThread.setObjectName(QStringLiteral("MattermostPostCache"));
    worker = new PostCacheWorker(std::move(databasePath), configuredLimits(), std::move(localAccountId));
    worker->moveToThread(&workerThread);
    QObject::connect(&workerThread, &QThread::finished,
                     worker, &QObject::deleteLater);
    workerThread.start();

    const auto provideKey = [this](const QByteArray& key) {
        if (key.size() != LocalMessageCrypto::KeyBytes) return;
        PostCacheWorker* currentWorker = worker;
        QMetaObject::invokeMethod(currentWorker, [currentWorker, key] {
            currentWorker->setEncryptionKey(key);
        }, Qt::QueuedConnection);
    };
    if (testKey.size() == LocalMessageCrypto::KeyBytes) {
        provideKey(testKey);
    } else {
        LocalContentKeyStore::request(&callbackContext, provideKey);
    }

    const auto watchLimit = [this](const char* key, int defaultValue) {
        auto* option = MLOptions::instance()->optionObject<int>(key, defaultValue);
        QObject::connect(option, &MLOptionObject::changed,
                         &callbackContext,
                         [this](const QVariant&) { refreshLimits(); });
    };
    watchLimit(POST_CACHE_DISK_CHANNEL_IDLE_HOURS,
               POST_CACHE_DISK_CHANNEL_IDLE_HOURS_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAX_MB, POST_CACHE_DISK_MAX_MB_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAX_POSTS, POST_CACHE_DISK_MAX_POSTS_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAX_THREAD_REPLIES,
               POST_CACHE_DISK_MAX_THREAD_REPLIES_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAINTENANCE_MINUTES,
               POST_CACHE_DISK_MAINTENANCE_MINUTES_DEFAULT);
}

void PostCacheService::forgetAccount(PostCacheService* service, const QString& localAccountId,
                                     const QString& server, const QString& userId)
{
    if (localAccountId.isEmpty())
        return;
    if (service) {
        auto* current = service->worker;
        QMetaObject::invokeMethod(current, [current, localAccountId, server, userId] {
            current->forgetAccount(localAccountId, server, userId);
        }, Qt::QueuedConnection);
        return;
    }
    dormantAccountCleanup().start(QRunnable::create(
        [path = defaultDatabasePath(false), localAccountId, server, userId] {
            PostCacheStore::forgetAccount(path, localAccountId, server, userId);
        }));
}

void PostCacheService::refreshLimits()
{
    if (!worker) {
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    const PostCacheStore::Limits limits = configuredLimits();
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, limits] {
            currentWorker->setLimits(limits);
        },
        Qt::QueuedConnection);
}

PostCacheService::~PostCacheService()
{
    if (!worker) {
        return;
    }

    if (workerThread.isRunning()) {
        // PostRepository owns this service on the application/backend thread.
        // Blocking here is safe and guarantees that all earlier queued writes
        // have reached SQLite before the worker connection is destroyed.
        Q_ASSERT(QThread::currentThread() != &workerThread);
        PostCacheWorker* const currentWorker = worker;
        QMetaObject::invokeMethod(currentWorker,
                                  [currentWorker] { currentWorker->shutdown(); },
                                  Qt::BlockingQueuedConnection);
        workerThread.quit();
        workerThread.wait();
    }
    worker = nullptr;
}

void PostCacheService::recordChannelOpened(const QString& server,
                                           const QString& userId,
                                           const QString& channelId,
                                           qint64 openedAt)
{
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty()) {
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker,
                              [currentWorker, server, userId, channelId, openedAt] {
                                  currentWorker->recordChannelOpened(server, userId,
                                                                     channelId, openedAt);
                              },
                              Qt::QueuedConnection);
}

void PostCacheService::storePosts(const QString& server,
                                  const QString& userId,
                                  const QJsonObject& postsObject,
                                  quint64 observationSequence)
{
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || postsObject.isEmpty()) {
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker,
                              [currentWorker, server, userId, postsObject,
                               observationSequence] {
                                  currentWorker->storePosts(server, userId, postsObject,
                                                            observationSequence);
                              },
                              Qt::QueuedConnection);
}

void PostCacheService::removePost(const QString& server,
                                  const QString& userId,
                                  const QString& postId,
                                  quint64 observationSequence)
{
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || postId.isEmpty()) {
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker,
                              [currentWorker, server, userId, postId,
                               observationSequence] {
                                  currentWorker->removePost(server, userId, postId,
                                                           observationSequence);
                              },
                              Qt::QueuedConnection);
}

void PostCacheService::updateAttachmentMetadata(const QString& server, const QString& userId,
                                                const QString& fileId, const QJsonObject& changes)
{
    if (!worker || server.isEmpty() || userId.isEmpty() || fileId.isEmpty() || changes.isEmpty())
        return;
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker, [currentWorker, server, userId, fileId, changes] {
        currentWorker->updateAttachmentMetadata(server, userId, fileId, changes);
    }, Qt::QueuedConnection);
}

void PostCacheService::loadAttachmentMetadata(const QString& server, const QString& userId,
                                              const QString& fileId, ReadCallback callback)
{
    if (!callback)
        return;
    if (!worker || server.isEmpty() || userId.isEmpty() || fileId.isEmpty()) {
        QMetaObject::invokeMethod(&callbackContext, [callback = std::move(callback)] {
            callback({});
        }, Qt::QueuedConnection);
        return;
    }
    const QPointer<QObject> context(&callbackContext);
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker,
        [currentWorker, server, userId, fileId, context, callback = std::move(callback)] {
            const auto metadata = currentWorker->loadAttachmentMetadata(server, userId, fileId);
            if (context)
                QMetaObject::invokeMethod(context.data(), [callback, metadata] {
                    callback(metadata);
                }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
}

void PostCacheService::loadPost(const QString& server,
                                const QString& userId,
                                const QString& postId,
                                ReadCallback callback)
{
    QPointer<QObject> context(&callbackContext);
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || postId.isEmpty()) {
        if (callback) {
            QMetaObject::invokeMethod(&callbackContext,
                                      [callback = std::move(callback)]() mutable {
                                          callback({});
                                      },
                                      Qt::QueuedConnection);
        }
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker,
                              [currentWorker, server, userId, postId, context,
                               callback = std::move(callback)]() mutable {
                                  QJsonObject result = currentWorker->loadPost(
                                      server, userId, postId);
                                  if (!context || !callback) {
                                      return;
                                  }
                                  QMetaObject::invokeMethod(
                                      context.data(),
                                      [callback = std::move(callback),
                                       result = std::move(result)]() mutable {
                                          callback(std::move(result));
                                      },
                                      Qt::QueuedConnection);
                              },
                              Qt::QueuedConnection);
}

void PostCacheService::loadLatestChannelRoots(const QString& server,
                                              const QString& userId,
                                              const QString& channelId,
                                              int limit,
                                              ReadCallback callback)
{
    QPointer<QObject> context(&callbackContext);
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty() || limit <= 0) {
        if (callback) {
            QMetaObject::invokeMethod(&callbackContext,
                                      [callback = std::move(callback)]() mutable {
                                          callback({});
                                      },
                                      Qt::QueuedConnection);
        }
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, limit, context,
         callback = std::move(callback)]() mutable {
            QJsonObject result = currentWorker->loadLatestChannelRoots(
                server, userId, channelId, limit);
            if (!context || !callback) {
                return;
            }
            QMetaObject::invokeMethod(
                context.data(),
                [callback = std::move(callback), result = std::move(result)]() mutable {
                    callback(std::move(result));
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

void PostCacheService::loadThread(const QString& server,
                                  const QString& userId,
                                  const QString& channelId,
                                  const QString& rootId,
                                  int limit,
                                  ReadCallback callback)
{
    QPointer<QObject> context(&callbackContext);
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty() || rootId.isEmpty() || limit <= 0) {
        if (callback) {
            QMetaObject::invokeMethod(&callbackContext,
                                      [callback = std::move(callback)]() mutable {
                                          callback({});
                                      },
                                      Qt::QueuedConnection);
        }
        return;
    }

    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, rootId, limit, context,
         callback = std::move(callback)]() mutable {
            QJsonObject result = currentWorker->loadThread(
                server, userId, channelId, rootId, limit);
            if (!context || !callback) {
                return;
            }
            QMetaObject::invokeMethod(
                context.data(),
                [callback = std::move(callback), result = std::move(result)]() mutable {
                    callback(std::move(result));
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

void PostCacheService::activityWindow(const QString& server, const QString& userId,
                                      const QString& channelId, QJsonObject write, ReadCallback read)
{
    if (!worker) {
        if (read) read({});
        return;
    }
    QPointer<QObject> context(&callbackContext);
    auto* current = worker;
    QMetaObject::invokeMethod(current, [=] {
        const auto result = current->activityWindow(server, userId, channelId, write);
        if (read && context)
            QMetaObject::invokeMethod(context.data(), [=] { read(result); }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void PostCacheService::storeChannelTailWindow(
    const QString& server,
    const QString& userId,
    const QString& channelId,
    const QStringList& chronologicalPostIds, ChannelHistoryMode mode)
{
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty()) {
        return;
    }
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, chronologicalPostIds, mode] {
            currentWorker->storeTailWindow(server, userId, channelId, QString(),
                                           chronologicalPostIds, mode);
        },
        Qt::QueuedConnection);
}

void PostCacheService::storeThreadTailWindow(
    const QString& server,
    const QString& userId,
    const QString& channelId,
    const QString& rootId,
    const QStringList& chronologicalReplyIds)
{
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty() || rootId.isEmpty()) {
        return;
    }
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, rootId,
         chronologicalReplyIds] {
            currentWorker->storeTailWindow(server, userId, channelId, rootId,
                                           chronologicalReplyIds);
        },
        Qt::QueuedConnection);
}

void PostCacheService::loadChannelTailWindow(const QString& server,
                                             const QString& userId,
                                             const QString& channelId,
                                             int limit,
                                             ReadCallback callback, ChannelHistoryMode mode)
{
    QPointer<QObject> context(&callbackContext);
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty() || limit <= 0) {
        if (callback) {
            QMetaObject::invokeMethod(&callbackContext,
                                      [callback = std::move(callback)]() mutable {
                                          callback({});
                                      },
                                      Qt::QueuedConnection);
        }
        return;
    }
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, limit, context, mode,
         callback = std::move(callback)]() mutable {
            QJsonObject result = currentWorker->loadTailWindow(
                server, userId, channelId, QString(), limit, mode);
            if (!context || !callback) {
                return;
            }
            QMetaObject::invokeMethod(
                context.data(),
                [callback = std::move(callback), result = std::move(result)]() mutable {
                    callback(std::move(result));
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

void PostCacheService::loadThreadTailWindow(const QString& server,
                                            const QString& userId,
                                            const QString& channelId,
                                            const QString& rootId,
                                            int limit,
                                            ReadCallback callback)
{
    QPointer<QObject> context(&callbackContext);
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty() || rootId.isEmpty() || limit <= 0) {
        if (callback) {
            QMetaObject::invokeMethod(&callbackContext,
                                      [callback = std::move(callback)]() mutable {
                                          callback({});
                                      },
                                      Qt::QueuedConnection);
        }
        return;
    }
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, rootId, limit, context,
         callback = std::move(callback)]() mutable {
            QJsonObject result = currentWorker->loadTailWindow(
                server, userId, channelId, rootId, limit);
            if (!context || !callback) {
                return;
            }
            QMetaObject::invokeMethod(
                context.data(),
                [callback = std::move(callback), result = std::move(result)]() mutable {
                    callback(std::move(result));
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

} // namespace Mattermost
