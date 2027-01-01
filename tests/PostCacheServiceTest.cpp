#include <QDateTime>
#include <QEventLoop>
#include <QJsonObject>
#include <QPointer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include "Settings.h"
#include "backend/PostCacheService.h"
#include "options/MLOptions.h"

using namespace Mattermost;

namespace {

QJsonObject makePost(const QString& id,
                     const QString& channelId,
                     const QString& rootId,
                     qint64 createAt)
{
    QJsonObject post;
    post.insert(QStringLiteral("id"), id);
    post.insert(QStringLiteral("channel_id"), channelId);
    post.insert(QStringLiteral("root_id"), rootId);
    post.insert(QStringLiteral("create_at"), createAt);
    post.insert(QStringLiteral("update_at"), createAt);
    post.insert(QStringLiteral("message"), id);
    return post;
}

QJsonObject waitForRead(const std::function<void(PostCacheService::ReadCallback)>& start)
{
    QEventLoop loop;
    QJsonObject result;
    bool completed = false;
    start([&, guard = QPointer<QEventLoop>(&loop)](QJsonObject object) {
        if (!guard) return;
        result = std::move(object);
        completed = true;
        loop.quit();
    });
    if (!completed) {
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    if (!completed)
        QTest::qFail("Cache read timed out", __FILE__, __LINE__);
    return result;
}

} // namespace

class PostCacheServiceTest : public QObject
{
    Q_OBJECT
private slots:
    void asyncReadsFollowQueuedWrites();
    void liveLimitChangesReachExistingWorker();
    void attachmentMetadataSurvivesRestart();
    void queuedCleanupPrecedesReassignment();
};

void PostCacheServiceTest::asyncReadsFollowQueuedWrites()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString server = QStringLiteral("https://example.invalid");
    const QString user = QStringLiteral("user");
    const QString channel = QStringLiteral("channel");
    const QString root = QStringLiteral("root");
    PostCacheService service(dir.filePath(QStringLiteral("posts.sqlite3")),
                             QByteArray(32, 'k'));

    service.recordChannelOpened(server, user, channel, QDateTime::currentMSecsSinceEpoch());
    QJsonObject posts;
    posts.insert(root, makePost(root, channel, QString(), 100));
    posts.insert(QStringLiteral("reply"),
                 makePost(QStringLiteral("reply"), channel, root, 200));
    service.storePosts(server, user, posts, 1);
    service.storeChannelTailWindow(server, user, channel, { root });
    service.storeChannelTailWindow(server, user, channel, { root, QStringLiteral("reply") }, ChannelHistoryMode::Inline);
    service.storeThreadTailWindow(server, user, channel, root,
                                  { QStringLiteral("reply") });

    const QJsonObject direct = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadPost(server, user, root, std::move(callback));
    });
    QCOMPARE(direct.value(QStringLiteral("id")).toString(), root);

    const QJsonObject channelTail = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadChannelTailWindow(server, user, channel, 10, std::move(callback));
    });
    QCOMPARE(channelTail.size(), 1);
    QVERIFY(channelTail.contains(root));

    const auto mixed = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadChannelTailWindow(server, user, channel, 10, std::move(callback), ChannelHistoryMode::Inline);
    });
    QCOMPARE(mixed, posts);

    const QJsonObject threadTail = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadThreadTailWindow(server, user, channel, root, 10, std::move(callback));
    });
    QCOMPARE(threadTail.size(), 1);
    QVERIFY(threadTail.contains(QStringLiteral("reply")));
}

void PostCacheServiceTest::liveLimitChangesReachExistingWorker()
{
    auto* maxPosts = MLOptions::instance()->optionObject<int>(
        POST_CACHE_DISK_MAX_POSTS, POST_CACHE_DISK_MAX_POSTS_DEFAULT);
    const int previousMaxPosts = maxPosts->value().toInt();
    const auto restore = qScopeGuard([&] { maxPosts->setValue(previousMaxPosts); });
    maxPosts->setValue(100);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString server = QStringLiteral("https://example.invalid");
    const QString user = QStringLiteral("user");
    const QString channel = QStringLiteral("channel");
    PostCacheService service(dir.filePath(QStringLiteral("posts.sqlite3")),
                             QByteArray(32, 'k'));

    service.recordChannelOpened(
        server, user, channel, QDateTime::currentMSecsSinceEpoch());

    QJsonObject posts;
    posts.insert(QStringLiteral("one"),
                 makePost(QStringLiteral("one"), channel, QString(), 100));
    posts.insert(QStringLiteral("two"),
                 makePost(QStringLiteral("two"), channel, QString(), 200));
    posts.insert(QStringLiteral("three"),
                 makePost(QStringLiteral("three"), channel, QString(), 300));
    service.storePosts(server, user, posts, 1);
    service.storeChannelTailWindow(server, user, channel,
                                   {QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});

    const QJsonObject before = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadChannelTailWindow(server, user, channel, 10, std::move(callback));
    });
    QCOMPARE(before.size(), 3);

    maxPosts->setValue(2);

    const QJsonObject after = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadChannelTailWindow(server, user, channel, 10, std::move(callback));
    });
    // PostCacheStore deliberately trims to a 95% low-water mark once a
    // hard limit is crossed. With a tiny test-only maxPosts=2 that means one
    // newest row remains; the production UI minimum (100) trims to 95.
    QCOMPARE(after.size(), 1);
    QVERIFY(after.contains(QStringLiteral("three")));
    // An incomplete tail alone cannot prove that the oldest row was evicted.
    for (const auto& id : {QStringLiteral("one"), QStringLiteral("two")}) {
        const auto evicted = waitForRead([&](PostCacheService::ReadCallback callback) {
            service.loadPost(server, user, id, std::move(callback));
        });
        QVERIFY(evicted.isEmpty());
    }
}

void PostCacheServiceTest::attachmentMetadataSurvivesRestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("posts.sqlite3"));
    const auto server = QStringLiteral("https://example.invalid");
    const auto user = QStringLiteral("alice");
    const auto file = QStringLiteral("file");
    const QByteArray key(32, 'k');
    {
        PostCacheService service(path, key);
        service.updateAttachmentMetadata(server, user, file, {{QStringLiteral("durationMs"), 24000}});
        service.updateAttachmentMetadata(server, user, file, {{QStringLiteral("videoWidth"), 640},
                                                              {QStringLiteral("videoHeight"), 480}});
        service.updateAttachmentMetadata(server, user, file, {{QStringLiteral("durationMs"), QJsonValue(QJsonValue::Null)}});
        service.updateAttachmentMetadata(server, QStringLiteral("bob"), file, {{QStringLiteral("durationMs"), 17000}});
    }
    PostCacheService service(path, key);
    const auto read = [&](const QString& account) {
        return waitForRead([&](PostCacheService::ReadCallback callback) {
            service.loadAttachmentMetadata(server, account, file, std::move(callback));
        });
    };
    const auto alice = read(user);
    QCOMPARE(alice.value(QStringLiteral("durationMs")).toInt(), 24000);
    QCOMPARE(alice.value(QStringLiteral("videoWidth")).toInt(), 640);
    QCOMPARE(alice.value(QStringLiteral("videoHeight")).toInt(), 480);
    const auto bob = read(QStringLiteral("bob"));
    QCOMPARE(bob.value(QStringLiteral("durationMs")).toInt(), 17000);
    QVERIFY(!bob.contains(QStringLiteral("videoWidth")));
    QVERIFY(read(QStringLiteral("charlie")).isEmpty());
}

void PostCacheServiceTest::queuedCleanupPrecedesReassignment()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("posts.sqlite3"));
    const auto server = QStringLiteral("https://example.invalid");
    const auto user = QStringLiteral("user");
    const auto local = QStringLiteral("local-account");
    const auto file = QStringLiteral("file");
    const QByteArray key(32, 'k');
    const auto read = [&](PostCacheService& cache, const QString& endpoint) {
        return waitForRead([&](PostCacheService::ReadCallback callback) {
            cache.loadAttachmentMetadata(endpoint, user, file, std::move(callback));
        });
    };
    PostCacheService cache(path, key, local);
    cache.updateAttachmentMetadata(server, user, file, {{QStringLiteral("durationMs"), 12}});
    PostCacheService::forgetAccount(&cache, local, server, user);
    const auto other = QStringLiteral("https://other.invalid");
    const QJsonObject current{{QStringLiteral("videoWidth"), 640}};
    cache.updateAttachmentMetadata(other, user, file, current);
    QCOMPARE(read(cache, other), current);
    PostCacheService replacement(path, key, QStringLiteral("replacement"));
    QVERIFY(read(replacement, server).isEmpty());
    replacement.updateAttachmentMetadata(server, user, file, current);
    QCOMPARE(read(replacement, server), current);
}

QTEST_MAIN(PostCacheServiceTest)
#include "PostCacheServiceTest.moc"
