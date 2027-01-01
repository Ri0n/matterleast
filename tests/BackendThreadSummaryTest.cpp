#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"

using namespace Mattermost;

namespace {
QString replyId(int n) { return QStringLiteral("reply-%1").arg(n); }
qint64 replyTime(int n) { return 1000000000000LL + qint64(n) * 1000; }

QJsonObject rootSnapshot(int count, int newest)
{
    return {
        {"id", "root"}, {"channel_id", "channel"},
        {"user_id", "user"}, {"message", "root"},
        {"create_at", replyTime(0)}, {"update_at", replyTime(0)},
        {"reply_count", count}, {"last_reply_at", replyTime(newest)}
    };
}

QJsonObject reply(int n)
{
    return {
        {"id", replyId(n)}, {"channel_id", "channel"},
        {"root_id", "root"}, {"user_id", "user"},
        {"message", QString::number(n)},
        {"create_at", replyTime(n)}, {"update_at", replyTime(n)}
    };
}
} // namespace

class BackendThreadSummaryTest : public QObject
{
    Q_OBJECT
private slots:
    void contextAppendPreservesTimelinePredecessors()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(), {{"id", "channel"}, {"type", "O"}});
        const auto row = [](const QString& id, int timestamp) {
            auto post = rootSnapshot(0, 0);
            post.insert("id", id);
            post.insert("create_at", replyTime(timestamp));
            return post;
        };
        channel.addPost(row("a", 1));
        QStringList previous;
        connect(&channel, &BackendChannel::onNewPosts, this, [&](const ChannelNewPosts& batch) {
            for (const auto& chunk : batch.postsToAdd)
                previous.append(chunk.previousPostId);
        });
        // Append a run, then backtrack on a timestamp tie and on an older row.
        channel.mergePostContext({"e", "b", "c", "d", "f"},
            {{"f", row("f", 2)}, {"d", row("d", 4)}, {"c", row("c", 4)},
             {"b", row("b", 3)}, {"e", row("e", 5)}});
        QStringList ids;
        for (const auto& post : channel.posts)
            ids.append(post->id);
        QCOMPARE(ids, QStringList({"a", "f", "b", "c", "d", "e"}));
        QCOMPARE(previous, QStringList({"a", "f", "f", "f", "d"}));
    }

    void delayedWebSocketReplyAlreadyCountedByRestSnapshot()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(),
                               QJsonObject {{"id", "channel"}, {"type", "O"}});
        BackendPost* root = channel.addPost(rootSnapshot(3, 3));
        QVERIFY(root);
        QCOMPARE(root->reply_count, int64_t(3));

        // REST loaded the root's reply_count but not reply bodies. The event
        // for reply 3 is new to our resident cache, not new to the server.
        BackendPost* late = channel.addPost(reply(3));
        QVERIFY(late);
        QCOMPARE(root->reply_count, int64_t(3));
        QCOMPARE(root->last_reply_at, uint64_t(replyTime(3)));

        // In contrast, reply 4 was not represented in that REST snapshot.
        QVERIFY(channel.addPost(reply(4)));
        QCOMPARE(root->reply_count, int64_t(4));
    }

    void reorderedWebSocketEventsAfterSnapshotAreEachCounted()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(),
                               QJsonObject {{"id", "channel"}, {"type", "O"}});
        BackendPost* root = channel.addPost(rootSnapshot(1, 1));
        QVERIFY(root);

        QVERIFY(channel.addPost(reply(3)));
        QCOMPARE(root->reply_count, int64_t(2));
        QVERIFY(channel.addPost(reply(2)));
        // Comparing with mutable last_reply_at would incorrectly skip #2.
        QCOMPARE(root->reply_count, int64_t(3));
        QCOMPARE(root->last_reply_at, uint64_t(replyTime(3)));

        // Neither live nor historical identities should be counted again after eviction.
        QVERIFY(channel.evictPostBody(replyId(3)));
        QVERIFY(channel.addPost(reply(3)));
        QVERIFY(channel.evictPostBody(replyId(2)));
        channel.mergePostContext(QJsonArray {replyId(2)}, QJsonObject {{replyId(2), reply(2)}});
        QVERIFY(channel.evictPostBody(replyId(2)));
        QVERIFY(channel.addPost(reply(2)));
        QCOMPARE(int(channel.replyIds(QStringLiteral("root")).size()), 2);
        QVERIFY(channel.addPost(reply(3)));
        QCOMPARE(root->reply_count, int64_t(3));
    }

    void refreshedServerSnapshotResetsReplyBoundary()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(),
                               QJsonObject {{"id", "channel"}, {"type", "O"}});
        BackendPost* root = channel.addPost(rootSnapshot(1, 1));
        QVERIFY(root);
        QVERIFY(channel.addPost(reply(2)));
        QCOMPARE(root->reply_count, int64_t(2));

        // A server refresh now includes #2 and #3. Even though #3 was
        // not resident, subsequent delivery must not add a phantom row.
        const QJsonObject snapshot = rootSnapshot(3, 3);
        channel.mergePostContext(QJsonArray {QStringLiteral("root")},
                                 QJsonObject {{QStringLiteral("root"), snapshot}});
        QCOMPARE(root->reply_count, int64_t(3));
        QVERIFY(channel.addPost(reply(3)));
        QCOMPARE(root->reply_count, int64_t(3));
        QVERIFY(channel.addPost(reply(4)));
        QCOMPARE(root->reply_count, int64_t(4));
    }

    void ownedBodySurvivesChannelDestruction()
    {
        Backend backend;
        auto channel = std::make_unique<BackendChannel>(backend.getStorage(),
            QJsonObject{{"id", "channel"}, {"type", "O"}});
        auto* post = channel->addPost(rootSnapshot(1, 1));
        QVERIFY(post);
        auto retained = post->shared_from_this();
        std::weak_ptr<BackendPost> weak = retained;
        QVERIFY(!channel->evictPostBody(post->id));
        channel.reset();
        QCOMPARE(retained.get(), post);
        QCOMPARE(retained->id, QStringLiteral("root"));
        retained.reset();
        QVERIFY(weak.expired());
    }

    void retainedBodyDoesNotOwnAuthor()
    {
        Storage storage;
        auto* user = storage.addUser(QJsonObject{{"id", "user"}, {"username", "author"}});
        QVERIFY(user);
        auto post = std::make_shared<BackendPost>(rootSnapshot(1, 1), storage);
        QCOMPARE(post->author.data(), static_cast<const BackendUser*>(user));
        storage.reset();
        QVERIFY(!post->author);
        QVERIFY(!post->isOwnPost());
    }

    void rootBodyCanBeEvictedWhileReplyRemainsResident()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(),
                               QJsonObject {{"id", "channel"}, {"type", "O"}});
        QVERIFY(channel.addPost(rootSnapshot(1, 1)));
        BackendPost* residentReply = channel.addPost(reply(1));
        QVERIFY(residentReply);
        QSignalSpy availability(&channel, &BackendChannel::onPostBodyAvailabilityChanged);
        QVERIFY(channel.evictPostBody(QStringLiteral("root")));
        QCOMPARE(availability.count(), 1);
        QCOMPARE(availability.first().first().toString(), QStringLiteral("root"));
        QCOMPARE(availability.first().at(1).toBool(), false);
        QCOMPARE(channel.postIdToPost.value(replyId(1)), residentReply);
        QCOMPARE(residentReply->root_id, QStringLiteral("root"));
        QVERIFY(!channel.postIdToPost.contains(QStringLiteral("root")));
        // A partial hydration must still recognize the known thread.
        auto snapshot = rootSnapshot(1, 1);
        snapshot.remove("reply_count");
        auto* restored = channel.addPost(snapshot);
        QVERIFY(restored && restored->has_thread);
        QCOMPARE(channel.postIdToPost.value(replyId(1)), residentReply);
    }

    void missingSnapshotBoundaryKeepsConservativeLocalCounting()
    {
        Backend backend;
        BackendChannel channel(backend.getStorage(),
                               QJsonObject {{"id", "channel"}, {"type", "O"}});
        QJsonObject snapshot = rootSnapshot(2, 2);
        snapshot.remove("last_reply_at");
        BackendPost* root = channel.addPost(snapshot);
        QVERIFY(root);
        QVERIFY(channel.addPost(reply(1)));
        // A partial payload does not prove whether that reply was counted.
        QCOMPARE(root->reply_count, int64_t(3));
    }
};

QTEST_MAIN(BackendThreadSummaryTest)
#include "BackendThreadSummaryTest.moc"
