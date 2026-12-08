#include <QDateTime>
#include <QEventLoop>
#include <QJsonObject>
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
    start([&](QJsonObject object) {
        result = std::move(object);
        completed = true;
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    if (!completed) {
        return {};
    }
    return result;
}

} // namespace

class PostCacheServiceTest : public QObject
{
    Q_OBJECT
private slots:
    void asyncReadsFollowQueuedWrites();
    void liveLimitChangesReachExistingWorker();
    void attachmentDurationSurvivesRestart();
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
    service.storeThreadTailWindow(server, user, channel, root,
                                  { QStringLiteral("reply") });

    const QJsonObject direct = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadPost(server, user, root, std::move(callback));
    });
    QCOMPARE(direct.value(QStringLiteral("id")).toString(), root);

    const QJsonObject roots = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadLatestChannelRoots(server, user, channel, 10, std::move(callback));
    });
    QVERIFY(roots.contains(root));
    QVERIFY(!roots.contains(QStringLiteral("reply")));

    const QJsonObject thread = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadThread(server, user, channel, root, 10, std::move(callback));
    });
    QVERIFY(thread.contains(root));
    QVERIFY(thread.contains(QStringLiteral("reply")));

    const QJsonObject channelTail = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadChannelTailWindow(server, user, channel, 10, std::move(callback));
    });
    QCOMPARE(channelTail.size(), 1);
    QVERIFY(channelTail.contains(root));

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

    const QJsonObject before = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadLatestChannelRoots(server, user, channel, 10, std::move(callback));
    });
    QCOMPARE(before.size(), 3);

    maxPosts->setValue(2);

    const QJsonObject after = waitForRead([&](PostCacheService::ReadCallback callback) {
        service.loadLatestChannelRoots(server, user, channel, 10, std::move(callback));
    });
    // PostCacheStore deliberately trims to a 95% low-water mark once a
    // hard limit is crossed. With a tiny test-only maxPosts=2 that means one
    // newest row remains; the production UI minimum (100) trims to 95.
    QCOMPARE(after.size(), 1);
    QVERIFY(after.contains(QStringLiteral("three")));

    maxPosts->setValue(previousMaxPosts);
}

void PostCacheServiceTest::attachmentDurationSurvivesRestart()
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
        service.storeAttachmentDuration(server, user, file, 24000);
        service.storeAttachmentDuration(server, user, file, 0);
        service.storeAttachmentDuration(server, QStringLiteral("bob"), file, 17000);
    }
    PostCacheService service(path, key);
    qint64 duration = -1;
    service.loadAttachmentDuration(server, user, file, [&](qint64 value) { duration = value; });
    QTRY_COMPARE(duration, qint64(24000));
    duration = -1;
    service.loadAttachmentDuration(server, QStringLiteral("bob"), file,
                                   [&](qint64 value) { duration = value; });
    QTRY_COMPARE(duration, qint64(17000));
    duration = -1;
    service.loadAttachmentDuration(server, QStringLiteral("charlie"), file,
                                   [&](qint64 value) { duration = value; });
    QTRY_COMPARE(duration, qint64(0));
}

QTEST_MAIN(PostCacheServiceTest)
#include "PostCacheServiceTest.moc"
