#include <QJsonArray>
#include <QtTest>

#include <QDateTime>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QSqlQuery>

#include "backend/PostCacheStore.h"

using namespace Mattermost;

namespace {

QJsonObject makePost(const QString& id,
                     const QString& channelId,
                     const QString& rootId,
                     qint64 createAt,
                     const QString& message = QString())
{
    QJsonObject post;
    post.insert(QStringLiteral("id"), id);
    post.insert(QStringLiteral("channel_id"), channelId);
    post.insert(QStringLiteral("root_id"), rootId);
    post.insert(QStringLiteral("create_at"), createAt);
    post.insert(QStringLiteral("update_at"), createAt);
    post.insert(QStringLiteral("message"), message.isEmpty() ? id : message);
    post.insert(QStringLiteral("user_id"), QStringLiteral("user"));
    return post;
}

void insertPost(QJsonObject& posts, const QJsonObject& post)
{
    posts.insert(post.value(QStringLiteral("id")).toString(), post);
}

} // namespace

class PostCacheStoreTest final : public QObject
{
    Q_OBJECT
private slots:
    void roundTripAndAccountIsolation();
    void directReadsRefreshOnlyStaleAccessTimes();
    void tailWindowRequiresProvenanceAndKeepsCompleteSuffix();
    void resetsPreUuidHistoryOnce_data();
    void resetsPreUuidHistoryOnce();
    void forgetsOnlyOwnedOrMatchingLegacyCache();
    void enforcesThreadAndGlobalLimits();
    void admitsOnlyRecentlyOpenedChannels();
};

void PostCacheStoreTest::roundTripAndAccountIsolation()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    PostCacheStore cache(directory.filePath(QStringLiteral("posts.sqlite3")));
    cache.setEncryptionKey(QByteArray(32, 'k'));
    QVERIFY(cache.open());
    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example/"),
                             QStringLiteral("alice-id")));
    QVERIFY(cache.recordChannelOpened(QStringLiteral("c1"),
                                      QDateTime::currentMSecsSinceEpoch()));

    const QString message = QStringLiteral("hello cache — compressed JSON survives round trip");
    QJsonObject posts;
    insertPost(posts, makePost(QStringLiteral("p1"), QStringLiteral("c1"),
                               QString(), 100, message));
    QCOMPARE(cache.storePosts(posts), 1);

    const QJsonObject loaded = cache.loadPost(QStringLiteral("p1"));
    QCOMPARE(loaded, posts.value(QStringLiteral("p1")).toObject());

    // Trailing slash normalization must resolve the same account.
    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example"),
                             QStringLiteral("alice-id")));
    QVERIFY(!cache.loadPost(QStringLiteral("p1")).isEmpty());

    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example"),
                             QStringLiteral("bob-id")));
    QVERIFY(cache.loadPost(QStringLiteral("p1")).isEmpty());

    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example"),
                             QStringLiteral("alice-id")));
    QVERIFY(!cache.loadPost(QStringLiteral("p1")).isEmpty());
}

void PostCacheStoreTest::directReadsRefreshOnlyStaleAccessTimes()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("cache.sqlite3"));
    const auto channel = QStringLiteral("channel-a");
    const auto id = QStringLiteral("post-a");
    PostCacheStore cache(path);
    cache.setEncryptionKey(QByteArray(32, 'k'));
    QVERIFY(cache.open());
    QVERIFY(cache.setAccount(QStringLiteral("https://example.invalid"), QStringLiteral("user-a")));
    QVERIFY(cache.recordChannelOpened(channel, QDateTime::currentMSecsSinceEpoch()));
    QJsonObject posts;
    insertPost(posts, makePost(id, channel, {}, 10));
    QCOMPARE(cache.storePosts(posts), 1);

    const auto connection = QStringLiteral("cache-access");
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("UPDATE posts SET last_access=0")));
        QCOMPARE(cache.loadPost(id), posts.value(id).toObject());
        QVERIFY(query.exec(QStringLiteral("SELECT last_access FROM posts")));
        QVERIFY(query.next());
        const auto touched = query.value(0).toLongLong();
        QVERIFY(touched > 0);
        query.finish();
        // A recent access should survive another read unchanged.
        const auto recent = touched - 1000;
        query.prepare(QStringLiteral("UPDATE posts SET last_access=?"));
        query.addBindValue(recent);
        QVERIFY(query.exec());
        QCOMPARE(cache.loadPost(id), posts.value(id).toObject());
        QVERIFY(query.exec(QStringLiteral("SELECT last_access FROM posts")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toLongLong(), recent);
    }
    QSqlDatabase::removeDatabase(connection);
}

void PostCacheStoreTest::tailWindowRequiresProvenanceAndKeepsCompleteSuffix()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    PostCacheStore cache(directory.filePath(QStringLiteral("posts.sqlite3")));
    cache.setEncryptionKey(QByteArray(32, 'k'));
    QVERIFY(cache.open());
    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example"),
                             QStringLiteral("alice-id")));
    QVERIFY(cache.recordChannelOpened(QStringLiteral("c1"),
                                      QDateTime::currentMSecsSinceEpoch()));

    QVERIFY(cache.recordChannelOpened("c2", QDateTime::currentMSecsSinceEpoch()));
    QJsonObject posts;
    auto root = makePost("r1", "c1", {}, 10);
    root.remove("root_id");
    insertPost(posts, root);
    insertPost(posts, makePost("foreign", "c2", {}, 15));
    insertPost(posts, makePost(QStringLiteral("r2"), QStringLiteral("c1"), QString(), 20));
    insertPost(posts, makePost(QStringLiteral("r3"), QStringLiteral("c1"), QString(), 30));
    insertPost(posts, makePost(QStringLiteral("t1"), QStringLiteral("c1"),
                               QStringLiteral("r2"), 21));
    insertPost(posts, makePost(QStringLiteral("t2"), QStringLiteral("c1"),
                               QStringLiteral("r2"), 22));
    insertPost(posts, makePost(QStringLiteral("t3"), QStringLiteral("c1"),
                               QStringLiteral("r2"), 23));
    QCOMPARE(cache.storePosts(posts), posts.size());

    QStringList many;
    QJsonObject batch;
    for (int i = 0; i < 60; ++i) {
        many.append(QStringLiteral("starter-%1").arg(i));
        insertPost(batch, makePost(many.last(), "c1", {}, 100 + i));
    }
    QCOMPARE(cache.storePosts(batch), 60);
    QVERIFY(cache.storeTailWindow("c1", {}, many, ChannelHistoryMode::Inline));
    const auto retained = cache.loadTailWindow("c1", {}, 100, ChannelHistoryMode::Inline);
    QCOMPARE(retained.size(), 50);
    QVERIFY(retained.contains(many.at(10)));
    QVERIFY(!retained.contains(many.at(9)));

    // A row bag alone never becomes an adjacency proof.
    QVERIFY(cache.loadTailWindow(QStringLiteral("c1"), QString(), 10).isEmpty());

    QVERIFY(cache.storeTailWindow(QStringLiteral("c1"), QString(),
                                  { QStringLiteral("r1"), QStringLiteral("r2"),
                                    QStringLiteral("r3") }));
    QJsonObject roots = cache.loadTailWindow(QStringLiteral("c1"), QString(), 10);
    QCOMPARE(roots.size(), 3);
    QCOMPARE(roots.value("r1").toObject(), root);
    const QJsonObject newest{{"r2", posts.value("r2")}, {"r3", posts.value("r3")}};
    QCOMPARE(cache.loadTailWindow("c1", {}, 2), newest);

    // A foreign channel or a reply in a collapsed root window breaks adjacency.
    for (const auto& invalid : {QStringLiteral("foreign"), QStringLiteral("t1")}) {
        QVERIFY(cache.storeTailWindow("c1", {}, {"r1", invalid, "r2", "r3"}));
        QCOMPARE(cache.loadTailWindow("c1", {}, 10), newest);
    }
    QVERIFY(cache.storeTailWindow("c1", {}, {"r1", "r2", "r3"}));

    QVERIFY(cache.storeTailWindow(QStringLiteral("c1"), QString(),
                                  { QStringLiteral("r2"), QStringLiteral("t1"),
                                    QStringLiteral("t2"), QStringLiteral("t3") }, ChannelHistoryMode::Inline));
    QCOMPARE(cache.loadTailWindow(QStringLiteral("c1"), QString(), 10, ChannelHistoryMode::Inline).size(), 4);

    QVERIFY(cache.storeTailWindow("c1", {}, {"r2", "r3"}));
    QCOMPARE(cache.loadTailWindow("c1", {}, 50).size(), 3);
    const QJsonObject activity{{"edge", 30}, {"items", QJsonArray{QJsonArray{"r3", 30}}}};
    cache.storeActivity("c1", activity);
    cache.storeActivity("c1", {{"edge", 20}});
    QCOMPARE(cache.loadActivity("c1"), activity);

    // Invalidating a middle row leaves only the newer contiguous suffix usable.
    QVERIFY(cache.removePost(QStringLiteral("r2")));
    roots = cache.loadTailWindow(QStringLiteral("c1"), QString(), 10);
    QCOMPARE(roots.size(), 1);
    QVERIFY(roots.contains(QStringLiteral("r3")));

    QVERIFY(cache.storeTailWindow(QStringLiteral("c1"), QStringLiteral("r2"),
                                  { QStringLiteral("t1"), QStringLiteral("t2"),
                                    QStringLiteral("t3") }));
    QJsonObject replies = cache.loadTailWindow(QStringLiteral("c1"),
                                               QStringLiteral("r2"), 2);
    QCOMPARE(replies.size(), 2);
    QVERIFY(replies.contains(QStringLiteral("t2")));
    QVERIFY(replies.contains(QStringLiteral("t3")));

    QVERIFY(cache.removePost(QStringLiteral("t2")));
    const auto mixed = cache.loadTailWindow(QStringLiteral("c1"), QString(), 10, ChannelHistoryMode::Inline);
    QCOMPARE(mixed.size(), 1);
    QVERIFY(mixed.contains(QStringLiteral("t3")));

    // Losing the newest row means the stored window can no longer seed a tail.
    QVERIFY(cache.removePost(QStringLiteral("t3")));
    QVERIFY(cache.loadTailWindow(QStringLiteral("c1"),
                                 QStringLiteral("r2"), 10).isEmpty());
}

void PostCacheStoreTest::resetsPreUuidHistoryOnce_data()
{
    QTest::addColumn<int>("version");
    QTest::addColumn<bool>("uuidColumn");
    QTest::newRow("original-windows") << 5 << false;
    QTest::newRow("inline-windows") << 6 << false;
    QTest::newRow("interrupted-upgrade") << 5 << true;
}

void PostCacheStoreTest::resetsPreUuidHistoryOnce()
{
    QFETCH(int, version);
    QFETCH(bool, uuidColumn);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("posts.sqlite3"));
    const auto channel = QStringLiteral("channel-a");
    const auto root = QStringLiteral("root-a");
    const auto reply = QStringLiteral("reply-a");
    const auto server = QStringLiteral("https://example.invalid");
    const auto user = QStringLiteral("user-a");
    const auto local = QStringLiteral("account-a");
    const auto file = QStringLiteral("file-a");
    const QJsonObject metadata{{QStringLiteral("durationMs"), 42}};
    QJsonObject posts;
    insertPost(posts, makePost(root, channel, {}, 10));
    insertPost(posts, makePost(reply, channel, root, 20));
    const auto open = [&](PostCacheStore& cache, const QString& owner) {
        cache.setEncryptionKey(QByteArray(32, 'k'));
        return cache.open() && cache.setAccount(server, user, owner);
    };
    {
        PostCacheStore cache(path);
        QVERIFY(open(cache, {}));
        QVERIFY(cache.recordChannelOpened(channel, QDateTime::currentMSecsSinceEpoch()));
        QVERIFY(cache.updateAttachmentMetadata(file, metadata));
        QCOMPARE(cache.storePosts(posts), 2);
        QVERIFY(cache.storeTailWindow(channel, {}, {root}));
        QVERIFY(cache.storeTailWindow(channel, root, {reply}));
        if (version == 6)
            QVERIFY(cache.storeTailWindow(channel, {}, {root, reply}, ChannelHistoryMode::Inline));
    }
    // Reconstruct the previous schema while retaining the encrypted bodies.
    const auto connection = QStringLiteral("legacy-cache");
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("PRAGMA foreign_keys=OFF")));
        QVERIFY(query.exec(QStringLiteral("CREATE TABLE legacy_accounts (id INTEGER PRIMARY KEY, "
                                          "server TEXT NOT NULL, user_id TEXT NOT NULL, UNIQUE(server,user_id))")));
        QVERIFY(query.exec(QStringLiteral("INSERT INTO legacy_accounts SELECT id,server,user_id FROM accounts")));
        QVERIFY(query.exec(QStringLiteral("DROP TABLE accounts")));
        QVERIFY(query.exec(QStringLiteral("ALTER TABLE legacy_accounts RENAME TO accounts")));
        if (uuidColumn)
            QVERIFY(query.exec(QStringLiteral("ALTER TABLE accounts ADD COLUMN local_id TEXT")));
        if (version == 5) {
            QVERIFY(query.exec(QStringLiteral("CREATE TABLE legacy AS SELECT account_id, channel_id, "
                                              "root_id, observed_at, post_ids FROM tail_windows")));
            QVERIFY(query.exec(QStringLiteral("DROP TABLE tail_windows")));
            QVERIFY(query.exec(QStringLiteral("ALTER TABLE legacy RENAME TO tail_windows")));
        }
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=%1").arg(version)));
    }
    QSqlDatabase::removeDatabase(connection);
    {
        PostCacheStore cache(path);
        QVERIFY(open(cache, local));
        QCOMPARE(cache.loadAttachmentMetadata(file), metadata);
        QCOMPARE(!cache.loadPost(root).isEmpty(), uuidColumn);
        QCOMPARE(!cache.loadPost(reply).isEmpty(), uuidColumn);
        // Refill just the bodies. No pre-upgrade window may survive.
        QVERIFY(cache.recordChannelOpened(channel, QDateTime::currentMSecsSinceEpoch()));
        QCOMPARE(cache.storePosts(posts), 2);
        QVERIFY(cache.loadTailWindow(channel, {}, 10).isEmpty());
        QVERIFY(cache.loadTailWindow(channel, root, 10).isEmpty());
        QVERIFY(cache.loadTailWindow(channel, {}, 10, ChannelHistoryMode::Inline).isEmpty());
        QVERIFY(cache.storeTailWindow(channel, {}, {root}));
        QVERIFY(cache.storeTailWindow(channel, root, {reply}));
        QVERIFY(cache.storeTailWindow(channel, {}, {root, reply}, ChannelHistoryMode::Inline));
    }
    PostCacheStore reopened(path);
    QVERIFY(open(reopened, local));
    QCOMPARE(reopened.loadTailWindow(channel, {}, 10).keys(), QStringList{root});
    QCOMPARE(reopened.loadTailWindow(channel, root, 10).keys(), QStringList{reply});
    QCOMPARE(reopened.loadTailWindow(channel, {}, 10, ChannelHistoryMode::Inline).size(), 2);
    QVERIFY(!reopened.setAccount(server, user, QStringLiteral("account-b")));
    QVERIFY(!reopened.hasAccount());
    QVERIFY(!reopened.setAccount(server, user));
    QVERIFY(!reopened.setAccount(QStringLiteral("https://other.invalid"), user, local));
    QVERIFY(!reopened.setAccount(server, QStringLiteral("user-b"), local));
    QVERIFY(reopened.setAccount(server, user, local));
    QVERIFY(!reopened.loadPost(root).isEmpty());
}

void PostCacheStoreTest::forgetsOnlyOwnedOrMatchingLegacyCache()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("posts.sqlite3"));
    const auto server = QStringLiteral("https://example.invalid");
    const auto alice = QStringLiteral("alice");
    const auto bob = QStringLiteral("bob");
    const auto file = QStringLiteral("file");
    const QJsonObject metadata{{QStringLiteral("durationMs"), 42}};
    {
        PostCacheStore cache(path);
        cache.setEncryptionKey(QByteArray(32, 'k'));
        QVERIFY(cache.open());
        QVERIFY(cache.setAccount(server, alice));
        QVERIFY(cache.updateAttachmentMetadata(file, metadata));
        QVERIFY(cache.setAccount(server, bob, QStringLiteral("account-b")));
        QVERIFY(cache.updateAttachmentMetadata(file, metadata));
    }
    // A dormant account can be removed without retrieving the content key.
    const auto local = QStringLiteral("account-a");
    QVERIFY(PostCacheStore::forgetAccount(path, local, server, bob));
    QVERIFY(PostCacheStore::forgetAccount(path, local, server, alice));
    PostCacheStore reopened(path);
    reopened.setEncryptionKey(QByteArray(32, 'k'));
    QVERIFY(reopened.open());
    QVERIFY(reopened.setAccount(server, alice, local));
    QVERIFY(reopened.loadAttachmentMetadata(file).isEmpty());
    QVERIFY(reopened.setAccount(server, bob, QStringLiteral("account-b")));
    QCOMPARE(reopened.loadAttachmentMetadata(file), metadata);
}

void PostCacheStoreTest::enforcesThreadAndGlobalLimits()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    PostCacheStore cache(directory.filePath(QStringLiteral("posts.sqlite3")));
    cache.setEncryptionKey(QByteArray(32, 'k'));
    QVERIFY(cache.open());
    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example"),
                             QStringLiteral("alice-id")));
    QVERIFY(cache.recordChannelOpened(QStringLiteral("c1"),
                                      QDateTime::currentMSecsSinceEpoch()));

    PostCacheStore::Limits limits;
    limits.maxBytes = 16 * 1024 * 1024;
    limits.maxPosts = 20;
    limits.maxPostsPerThread = 2;
    cache.setLimits(limits);

    QJsonObject threadPosts;
    insertPost(threadPosts, makePost(QStringLiteral("root"), QStringLiteral("c1"), QString(), 1));
    for (int i = 0; i < 5; ++i) {
        insertPost(threadPosts,
                   makePost(QStringLiteral("reply-%1").arg(i), QStringLiteral("c1"),
                            QStringLiteral("root"), 10 + i));
    }
    QCOMPARE(cache.storePosts(threadPosts), threadPosts.size());

    QCOMPARE(cache.stats().postCount, qint64(3));
    for (const auto& id : {QStringLiteral("root"), QStringLiteral("reply-3"), QStringLiteral("reply-4")})
        QCOMPARE(cache.loadPost(id), threadPosts.value(id).toObject());

    limits.maxPosts = 3;
    limits.maxPostsPerThread = 20;
    cache.setLimits(limits);

    QJsonObject roots;
    for (int i = 0; i < 10; ++i) {
        insertPost(roots,
                   makePost(QStringLiteral("root-%1").arg(i), QStringLiteral("c1"),
                            QString(), 100 + i));
    }
    QCOMPARE(cache.storePosts(roots), roots.size());
    cache.maintenance();

    const PostCacheStore::Stats stats = cache.stats();
    QVERIFY(stats.postCount <= 3);
    QVERIFY(stats.payloadBytes > 0);
    QVERIFY(stats.databaseBytes > 0);
}

void PostCacheStoreTest::admitsOnlyRecentlyOpenedChannels()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    PostCacheStore cache(directory.filePath(QStringLiteral("posts.sqlite3")));
    cache.setEncryptionKey(QByteArray(32, 'k'));
    QVERIFY(cache.open());
    QVERIFY(cache.setAccount(QStringLiteral("https://chat.example"),
                             QStringLiteral("alice-id")));

    PostCacheStore::Limits limits;
    limits.maxChannelIdleMs = 1000;
    cache.setLimits(limits);

    QJsonObject posts;
    insertPost(posts, makePost(QStringLiteral("cold"), QStringLiteral("cold-channel"),
                               QString(), 1));
    QCOMPARE(cache.storePosts(posts), 0);

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVERIFY(cache.recordChannelOpened(QStringLiteral("hot-channel"), now));
    QJsonObject hotPosts = posts;
    insertPost(hotPosts, makePost(QStringLiteral("hot"), QStringLiteral("hot-channel"),
                                  QString(), 2));
    insertPost(hotPosts, makePost(QStringLiteral("hot-b"), QStringLiteral("hot-channel"),
                                  QString(), 3));
    QCOMPARE(cache.storePosts(hotPosts), 2);
    QVERIFY(cache.loadPost(QStringLiteral("cold")).isEmpty());
    QVERIFY(!cache.loadPost(QStringLiteral("hot-b")).isEmpty());
    QVERIFY(!cache.loadPost(QStringLiteral("hot")).isEmpty());

    // A deliberately old visit may seed metadata, but it must not admit data.
    QVERIFY(cache.recordChannelOpened(QStringLiteral("old-channel"), now - 2000));
    QJsonObject oldPosts;
    insertPost(oldPosts, makePost(QStringLiteral("old"), QStringLiteral("old-channel"),
                                  QString(), 3));
    QCOMPARE(cache.storePosts(oldPosts), 0);

    // Let the hot channel become older than the configured horizon and verify
    // maintenance removes both its post payload and stale usage metadata.
    QTest::qWait(1100);
    cache.maintenance();
    QVERIFY(cache.loadPost(QStringLiteral("hot")).isEmpty());
}

QTEST_GUILESS_MAIN(PostCacheStoreTest)
#include "PostCacheStoreTest.moc"
