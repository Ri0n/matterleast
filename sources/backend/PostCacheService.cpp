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

#include "PostCacheStore.h"
#include "AttachmentCacheFiles.h"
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

QString defaultDatabasePath()
{
    const QDir cacheRoot(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    // Dispose of the old plaintext cache; this cache is never authoritative.
    // The new filename also ensures the old payload format is never re-used.
    const QString legacy = cacheRoot.filePath(QStringLiteral("post-cache/posts.sqlite3"));
    QFile::remove(legacy);
    QFile::remove(legacy + QStringLiteral("-wal"));
    QFile::remove(legacy + QStringLiteral("-shm"));
    return cacheRoot.filePath(QStringLiteral("post-cache/posts-encrypted-v1.sqlite3"));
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
    limits.maxAttachmentBytes = std::max<qint64>(0,
        qint64(optionInt(CACHE_SIZE_MB, CACHE_SIZE_MB_DEFAULT)) * MiB);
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
    PostCacheWorker(QString path, PostCacheStore::Limits configuredLimits)
        : databasePath(std::move(path))
        , limits(std::move(configuredLimits))
    {
    }

    void setEncryptionKey(const QByteArray& key)
    {
        if (key.size() == LocalMessageCrypto::KeyBytes) _encryptionKey = key;
    }

    void storeAttachmentMetadata(const QString& server, const QString& userId,
                                 const QString& fileId, const QJsonObject& fields)
    {
        if (selectAccount(server, userId)) {
            store->storeAttachmentMetadata(fileId, fields);
        } else if (fields.contains(QStringLiteral("cache_file"))) {
            // Even without a keychain/SQLite connection, bound private
            // originals. Do not write unencrypted metadata as a fallback.
            AttachmentCacheFiles::prune(AttachmentCacheFiles::directory(databasePath), limits.maxAttachmentBytes);
        }
    }

    QJsonObject loadAttachmentMetadata(const QString& server, const QString& userId, const QStringList& fileIds)
    {
        return selectAccount(server, userId) ? store->loadAttachmentMetadata(fileIds) : QJsonObject{};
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

    void storeTailWindow(const QString& server,
                         const QString& userId,
                         const QString& channelId,
                         const QString& rootId,
                         const QStringList& chronologicalPostIds)
    {
        if (channelId.isEmpty() || !selectAccount(server, userId)) {
            return;
        }
        store->storeTailWindow(channelId, rootId, chronologicalPostIds);
    }

    QJsonObject loadTailWindow(const QString& server,
                               const QString& userId,
                               const QString& channelId,
                               const QString& rootId,
                               int limit)
    {
        if (channelId.isEmpty() || limit <= 0 || !selectAccount(server, userId)) {
            return {};
        }
        return store->loadTailWindow(channelId, rootId, limit);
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
            store = std::make_unique<PostCacheStore>(databasePath);
            store->setEncryptionKey(_encryptionKey);
            store->setLimits(limits);
            if (!store->open()) {
                store.reset();
                return false;
            }
        }
        return store->setAccount(server, userId);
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
    QByteArray _encryptionKey;
    PostCacheStore::Limits limits;
    std::unique_ptr<PostCacheStore> store;
    QHash<QString, InvalidationWatermark> invalidationWatermarks;
};

PostCacheService::PostCacheService()
    : PostCacheService(defaultDatabasePath())
{
}

PostCacheService::PostCacheService(QString databasePath, QByteArray testKey)
    : attachmentFilesDirectory(AttachmentCacheFiles::directory(databasePath))
{
    workerThread.setObjectName(QStringLiteral("MattermostPostCache"));
    worker = new PostCacheWorker(std::move(databasePath), configuredLimits());
    worker->moveToThread(&workerThread);
    QObject::connect(&workerThread, &QThread::finished,
                     worker, &QObject::deleteLater);
    workerThread.start();

    const auto provideKey = [this](const QByteArray& key) {
        keyResolved = true;
        if (key.size() == LocalMessageCrypto::KeyBytes) {
            PostCacheWorker* currentWorker = worker;
            QMetaObject::invokeMethod(currentWorker, [currentWorker, key] {
                currentWorker->setEncryptionKey(key);
            }, Qt::QueuedConnection);
        }
        // Startup may materialize cached media before the async keychain
        // response. Run its reads/writes in order after key delivery.
        auto commands = std::move(pendingAttachmentCommands);
        pendingAttachmentCommands.clear();
        for (auto& command : commands)
            command();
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
    watchLimit(CACHE_SIZE_MB, CACHE_SIZE_MB_DEFAULT);
    watchLimit(POST_CACHE_DISK_CHANNEL_IDLE_HOURS,
               POST_CACHE_DISK_CHANNEL_IDLE_HOURS_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAX_MB, POST_CACHE_DISK_MAX_MB_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAX_POSTS, POST_CACHE_DISK_MAX_POSTS_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAX_THREAD_REPLIES,
               POST_CACHE_DISK_MAX_THREAD_REPLIES_DEFAULT);
    watchLimit(POST_CACHE_DISK_MAINTENANCE_MINUTES,
               POST_CACHE_DISK_MAINTENANCE_MINUTES_DEFAULT);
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

void PostCacheService::storeAttachmentMetadata(const QString& server, const QString& userId,
                                               const QString& fileId, const QJsonObject& fields)
{
    if (!worker || server.isEmpty() || userId.isEmpty() || fileId.isEmpty() || fields.isEmpty())
        return;
    if (!keyResolved) {
        pendingAttachmentCommands.append([this, server, userId, fileId, fields] {
            storeAttachmentMetadata(server, userId, fileId, fields);
        });
        return;
    }
    auto* currentWorker = worker;
    QMetaObject::invokeMethod(currentWorker, [currentWorker, server, userId, fileId, fields] {
        currentWorker->storeAttachmentMetadata(server, userId, fileId, fields);
    }, Qt::QueuedConnection);
}

void PostCacheService::loadAttachmentMetadata(const QString& server, const QString& userId,
                                              const QStringList& fileIds, ReadCallback callback)
{
    if (!worker || !callback)
        return;
    if (!keyResolved) {
        pendingAttachmentCommands.append([this, server, userId, fileIds, callback = std::move(callback)]() mutable {
            loadAttachmentMetadata(server, userId, fileIds, std::move(callback));
        });
        return;
    }
    auto* currentWorker = worker;
    const QPointer<QObject> context(&callbackContext);
    QMetaObject::invokeMethod(currentWorker, [currentWorker, server, userId, fileIds, context,
                                            callback = std::move(callback)]() mutable {
        auto result = currentWorker->loadAttachmentMetadata(server, userId, fileIds);
        if (context)
            QMetaObject::invokeMethod(context.data(), [callback = std::move(callback), result = std::move(result)]() mutable {
                callback(std::move(result));
            }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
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

void PostCacheService::storeChannelTailWindow(
    const QString& server,
    const QString& userId,
    const QString& channelId,
    const QStringList& chronologicalPostIds)
{
    if (!worker || server.trimmed().isEmpty() || userId.trimmed().isEmpty()
        || channelId.isEmpty()) {
        return;
    }
    PostCacheWorker* const currentWorker = worker;
    QMetaObject::invokeMethod(
        currentWorker,
        [currentWorker, server, userId, channelId, chronologicalPostIds] {
            currentWorker->storeTailWindow(server, userId, channelId, QString(),
                                           chronologicalPostIds);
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
            QJsonObject result = currentWorker->loadTailWindow(
                server, userId, channelId, QString(), limit);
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
