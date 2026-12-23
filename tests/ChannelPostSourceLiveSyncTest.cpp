#include <QtTest>

#include <functional>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QScrollBar>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QWheelEvent>


#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/PostRepository.h"
#include "backend/PostVisibilityPolicy.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendPost.h"
#include "chat-area/ChatArea.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/ChannelPostSource.h"
#include "chat-area/LatestResponsePostSource_p.h"
#include "chat-area/FilteredPostSource.h"

using namespace Mattermost;

namespace {

QString postId(int index)
{
    return QStringLiteral("post%1").arg(index, 22, 10, QLatin1Char('0'));
}

qint64 timestamp(int index)
{
    return 1000000000000LL + index * 1000LL;
}

QJsonObject rootPost(int index)
{
    return {
        {QStringLiteral("id"), postId(index)},
        {QStringLiteral("channel_id"), QStringLiteral("channel")},
        {QStringLiteral("user_id"), QStringLiteral("user")},
        {QStringLiteral("message"), QString::number(index)},
        {QStringLiteral("create_at"), timestamp(index)},
        {QStringLiteral("update_at"), timestamp(index)},
    };
}

QJsonObject channelJson(int rootCount, qint64 lastRootAt)
{
    return {
        {QStringLiteral("id"), QStringLiteral("channel")},
        {QStringLiteral("type"), QStringLiteral("D")},
        {QStringLiteral("name"), QStringLiteral("other-user")},
        {QStringLiteral("total_msg_count"), rootCount},
        {QStringLiteral("total_msg_count_root"), rootCount},
        {QStringLiteral("last_post_at"), lastRootAt},
        {QStringLiteral("last_root_post_at"), lastRootAt},
    };
}

// Real localhost HTTP cursor endpoint. The test deliberately keeps the
// channel's original root-count estimate stale after the server grows.
class ChannelServer final : public QTcpServer
{
public:
    int latest = 1;
    int replyIndex = 2;
    int replyStart = 0;
    int beforeLimit = -1;
    bool holdStarterRequests = false;
    int heldStarters = 0;
    bool reportBoundary = false;
    bool holdNextBefore = false;
    std::function<void()> resumeBefore;
    QSet<int> hidden, missingStarters;
    QList<QUrl> requests;

    ChannelServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket,
                        [this, socket] {
                    QByteArray bytes = socket->property("incoming").toByteArray()
                        + socket->readAll();
                    socket->setProperty("incoming", bytes);
                    if (!bytes.contains("\r\n\r\n")
                        || socket->property("answered").toBool()) return;
                    socket->setProperty("answered", true);

                    const QUrl url(QString::fromUtf8(bytes.split(' ').value(1)));
                    if (holdStarterRequests && url.path().contains(QStringLiteral("/posts/post"))) {
                        ++heldStarters;
                        return;
                    }
                    if (!url.path().endsWith(QStringLiteral("/posts"))) {
                        const QByteArray body = url.path() == QStringLiteral("/api/v4/users/me")
                            ? QByteArrayLiteral(R"({"id":"user-id","username":"test-user"})")
                            : QByteArrayLiteral("{}");
                        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                      "Connection: close\r\nContent-Length: "
                                      + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                        socket->disconnectFromHost();
                        return;
                    }
                    requests.push_back(url);
                    const QUrlQuery query(url);
                    int first = 1;
                    int last = latest;
                    if (query.hasQueryItem(QStringLiteral("after"))) {
                        const QString cursor =
                            query.queryItemValue(QStringLiteral("after"));
                        for (int i = 1; i <= latest; ++i) {
                            if (postId(i) == cursor) {
                                first = i + 1;
                                break;
                            }
                        }
                    } else if (query.hasQueryItem(QStringLiteral("before"))) {
                        const auto cursor = query.queryItemValue(QStringLiteral("before"));
                        while (last > 0 && postId(last) != cursor) --last;
                        --last;
                    } else {
                        first = qMax(1, latest - 9);
                    }
                    QJsonObject posts;
                    QJsonArray order;
                    int limit = query.queryItemValue(
                        QStringLiteral("per_page")).toInt();
                    if (beforeLimit >= 0 && query.hasQueryItem(QStringLiteral("before")))
                        limit = qMin(limit, beforeLimit);
                    if (query.hasQueryItem(QStringLiteral("after")))
                        last = qMin(last, first + limit - 1);
                    int count = 0;
                    for (int i = last; i >= first && count < limit; --i) {
                        order.append(postId(i));
                        auto body = rootPost(i);
                        if (hidden.contains(i))
                            body.insert("type", "system_join_channel");
                        if (missingStarters.contains(i))
                            body.insert("root_id", postId(i + latest));
                        if ((i == replyIndex || (replyStart && i >= replyStart))
                            && query.queryItemValue(QStringLiteral("collapsedThreads")) == QStringLiteral("false")) {
                            body.insert(QStringLiteral("root_id"), postId(1));
                            posts.insert(postId(1), rootPost(1));
                        }
                        posts.insert(postId(i), body);
                        ++count;
                    }
                    QJsonObject response {
                        {QStringLiteral("order"), order},
                        {QStringLiteral("posts"), posts}
                    };
                    if (reportBoundary)
                        response.insert("prev_post_id", last > count ? postId(last - count) : QString());
                    const QByteArray json = QJsonDocument(response).toJson(QJsonDocument::Compact);
                    const QByteArray reply = QByteArrayLiteral(
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                        "Connection: close\r\nContent-Length: ")
                        + QByteArray::number(json.size()) + "\r\n\r\n" + json;
                    const auto send = [socket = QPointer<QTcpSocket>(socket), reply] {
                        if (!socket) return;
                        socket->write(reply);
                        socket->disconnectFromHost();
                    };
                    if (holdNextBefore && query.hasQueryItem("before")) {
                        holdNextBefore = false;
                        resumeBefore = send;
                    } else {
                        send();
                    }
                });
            }
        });
    }
};

} // namespace

class ChannelPostSourceLiveSyncTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Establish the Windows settings scope before MLOptions is created.
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("channel-post-source-live-sync-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

    void sparseHistoryIndex()
    {
        struct Probe final : IndexedPostSource {
            using IndexedPostSource::IndexedPostSource;
            using IndexedPostSource::assignExactWindow;
            using IndexedPostSource::resizeLogicalTail;
            mutable int lookups = 0;
            bool isAvailable(int index) const override
            {
                ++lookups;
                return IndexedPostSource::isAvailable(index);
            }
            void requestRange(int, int, RequestReason, quint64) override {}
        };
        SingleAccountTestSession fixture(QStringLiteral("sparse-history"));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(2, timestamp(2)));
        QVERIFY(channel.addPost(rootPost(1)));
        QVERIFY(channel.addPost(rootPost(2)));
        const auto a = postId(1);
        const auto b = postId(2);
        for (int count : {10000, 100000, 1000000}) {
            Probe source(channel);
            source.resizeLogicalTail(count);
            source.assignExactWindow(count - 2, {a, b});
            FilteredPostSource filtered(source, [a](const BackendPost& post) { return post.id != a; });
            QCOMPARE(filtered.availableIndices(), QVector<int>{count - 2});
            QVERIFY(source.lookups < 20);
            source.lookups = 0;
            source.resizeLogicalTail(count + 1);
            source.assignExactWindow(count, {postId(3)});
            QVERIFY(source.lookups < 20);
            QCOMPARE(source.indexOfPost(postId(3)), count);
            source.resizeLogicalTail(count);
            QCOMPARE(source.indexOfPost(postId(3)), -1);
            source.assignExactWindow(count - 2, {b, a});
            QCOMPARE(source.indexOfPost(a), count - 1);
            QCOMPARE(source.indexOfPost(b), count - 2);
            source.assignExactWindow(0, {a});
            QCOMPARE(source.indexOfPost(a), 0);
            QVERIFY(source.postIdAt(count - 1).isEmpty());
            QVERIFY(!source.assignExactWindow(0, {a}).mappingChanged);
        }
    }

    void inlineHistoryIncludesReplies()
    {
        ChannelServer server;
        server.latest = 3;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("mixed-history"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto json = channelJson(2, timestamp(3));
        json.insert(QStringLiteral("total_msg_count"), 3);
        BackendChannel channel(backend.getStorage(), json);
        ChannelPostSource mixed(account.posts(), channel, nullptr, ChannelHistoryMode::Inline);
        QCOMPARE(mixed.itemCount(), 3);
        mixed.requestRange(0, 2, AbstractPostSource::RequestReason::Initial, 0);
        // A live reply can arrive before the queued startup read completes.
        auto reply = rootPost(2);
        reply.insert(QStringLiteral("root_id"), postId(1));
        auto* live = channel.addPost(reply);
        QVERIFY(live);
        emit channel.onNewPost(*live);
        // The HTTP snapshot includes the reply but predates this standalone post.
        auto* standalone = channel.addPost(rootPost(4));
        QVERIFY(standalone);
        emit channel.onNewPost(*standalone);
        QTRY_VERIFY(mixed.isAvailable(0));
        QCOMPARE(mixed.itemCount(), 4);
        QCOMPARE(server.requests.size(), 1);
        QTRY_VERIFY(mixed.isAvailable(1));
        QCOMPARE(mixed.postAt(1)->root_id, postId(1));
        for (int i = 0; i < 4; ++i) QCOMPARE(mixed.postIdAt(i), postId(i + 1));
        QCOMPARE(mixed.postAt(3), standalone);
        QCOMPARE(mixed.indexOfPost(standalone->id), 3);
    }

    void inlineHistoryKeepsStandalonePostAcrossPageBoundary()
    {
        ChannelServer server;
        server.latest = 12;
        server.replyIndex = 3;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("inline-pages"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto json = channelJson(11, timestamp(12));
        json.insert(QStringLiteral("total_msg_count"), 12);
        BackendChannel channel(backend.getStorage(), json);
        ChannelPostSource source(fixture.account.posts(), channel, nullptr, ChannelHistoryMode::Inline);
        source.requestRange(2, 11, AbstractPostSource::RequestReason::Initial, 0);
        QTRY_VERIFY(source.isAvailable(2));
        // The starter is supplied as context outside the ten ordered rows.
        QVERIFY(channel.postIdToPost.contains(postId(1)));
        QVERIFY(source.postIdAt(1).isEmpty());
        source.requestRange(0, 1, AbstractPostSource::RequestReason::Scroll, 0);
        QTRY_VERIFY(source.isAvailable(0));
        QCOMPARE(source.itemCount(), 12);
        for (int i = 0; i < 12; ++i)
            QCOMPARE(source.postIdAt(i), postId(i + 1));
    }

    void recoveredConnectionFetchesMissedRootsInOrder()
    {
        ChannelServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("channel-live-sync"));
        auto& [manager, account, session, backend] = fixture;
        // Use only the origin of this test's HTTP fixture.
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(
            backend.getStorage(), channelJson(1, timestamp(1)));
        QVERIFY(channel.addPost(rootPost(1)));
        ChannelPostSource source(account.posts(), channel);
        QCOMPARE(source.itemCount(), 1);
        // Let initial cache-tail validation finish against the old server
        // snapshot before simulating messages that arrived during sleep.
        QTRY_VERIFY(!server.requests.isEmpty());
        QTest::qWait(30);
        server.requests.clear();

        server.latest = 4;
        source.setRecoveryDemand(false);
        emit backend.onRealtimeRecovered();
        emit backend.onRealtimeRecovered();
        QTest::qWait(30);
        QVERIFY(server.requests.isEmpty());
        QCOMPARE(source.itemCount(), 1);
        source.setRecoveryDemand(true);
        QTRY_COMPARE(source.itemCount(), 4);
        for (int i = 1; i <= 4; ++i) {
            QCOMPARE(source.postIdAt(i - 1), postId(i));
            QVERIFY(source.isAvailable(i - 1));
        }
        QCOMPARE(source.indexOfPost(postId(4)), 3);
        bool fetchedSinceFirst = false;
        for (const QUrl& request : server.requests) {
            if (QUrlQuery(request).queryItemValue(QStringLiteral("after"))
                == postId(1)) {
                fetchedSinceFirst = true;
            }
        }
        QVERIFY(fetchedSinceFirst);
    }

    void coldPollDoesNotReplayHistoryAfterAnAlreadyVisibleTail()
    {
        ChannelServer server;
        server.latest = 5;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* account = manager.createAccount();
        BackendLoginData credentials;
        credentials.domain = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        credentials.token = QStringLiteral("test-token");
        credentials.username = QStringLiteral("test-user");
        account->login(credentials, {}, [](bool, const QString&) {},
                       Account::TokenPersistence::AlreadyStored);
        QTRY_VERIFY(account->backend() && account->backend()->loggedIn());

        BackendChannel channel(account->backend()->getStorage(), channelJson(4, timestamp(4)));
        QObject consumer;
        QStringList live;
        connect(&channel, &BackendChannel::onNewPost, &consumer,
                [&live](BackendPost& post) { live.append(post.id); });
        account->posts().setChannelUpdatesRequested(consumer, channel, true);

        // The poll started cold. A smaller timeline load wins the race and
        // maps the known newest root before the poll response arrives.
        QVERIFY(channel.addPost(rootPost(4)));
        ChannelPostSource source(account->posts(), channel);
        QCOMPARE(source.postIdAt(3), postId(4));
        QTRY_VERIFY(live.contains(postId(5)));
        QCOMPARE(live, QStringList{postId(5)});
        QVERIFY(channel.postIdToPost.contains(postId(1)));
        QCOMPARE(source.itemCount(), 5);
        QCOMPARE(source.postIdAt(3), postId(4));
        QCOMPARE(source.postIdAt(4), postId(5));
    }

    void transientBackendEventExtendsSemanticTail()
    {
        SingleAccountTestSession fixture(QStringLiteral("channel-live-sync"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel channel(
            backend.getStorage(), channelJson(1, timestamp(1)));
        BackendPost* first = channel.addPost(rootPost(1));
        QVERIFY(first);

        ChannelPostSource source(account.posts(), channel);
        QCOMPARE(source.itemCount(), 1);
        QCOMPARE(source.postIdAt(0), postId(1));
        QVERIFY(source.isAvailable(0));

        // Reproduce WebSocketEventHandler's cold-channel path: the post is
        // delivered globally but deliberately not retained in BackendChannel.
        BackendPost transient(rootPost(2), backend.getStorage());
        QVERIFY(!channel.postIdToPost.contains(transient.id));

        QSignalSpy countChanged(&source, &AbstractPostSource::itemCountChanged);
        emit backend.onNewPost(channel, transient);

        QCOMPARE(countChanged.size(), 1);
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.indexOfPost(postId(2)), 1);
        QCOMPARE(source.postIdAt(1), postId(2));
        QVERIFY(!source.isAvailable(1));

        // A later normal server page rehydrates the body. The semantic row
        // already exists, so it becomes available in place rather than appearing
        // only after source/process reconstruction.
        QSignalSpy bodyChanged(
            &source, &AbstractPostSource::bodyAvailabilityChanged);
        channel.mergePostContext(
            QJsonArray {postId(2)},
            QJsonObject {{postId(2), rootPost(2)}});

        QVERIFY(source.isAvailable(1));
        QVERIFY(source.postAt(1));
        QCOMPARE(source.postAt(1)->id, postId(2));
        QVERIFY(!bodyChanged.isEmpty());
    }

    void deletedBodiesRetireTheirSlotsButLiveEvictionDoesNot()
    {
        ChannelServer server;
        server.latest = 10;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("channel-deleted-rows"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(backend.getStorage(), channelJson(10, timestamp(10)));
        QVERIFY(channel.addPost(rootPost(10)));
        ChannelPostSource source(account.posts(), channel);
        QTRY_COMPARE(source.postIdAt(0), postId(1));
        QCOMPARE(source.itemCount(), 10);

        QSignalSpy removed(&source, &AbstractPostSource::itemsRemoved);
        QSignalSpy availability(&source, &AbstractPostSource::bodyAvailabilityChanged);
        QSignalSpy remapped(&source, &AbstractPostSource::layoutChanged);
        channel.deletePost(postId(8));
        channel.deletePost(postId(9));
        QCOMPARE(source.itemCount(), 10);
        QVERIFY(source.postAt(7) && source.postAt(7)->isDeleted);
        QVERIFY(source.postAt(8) && source.postAt(8)->isDeleted);

        // Add outgoing roots before leaving the conversation.
        for (int i = 11; i <= 12; ++i) {
            channel.total_msg_count_root = i;
            BackendPost* post = channel.addPost(rootPost(i));
            QVERIFY(post);
            emit channel.onNewPost(*post);
        }
        QCOMPARE(source.itemCount(), 12);

        // The timeline source outlives its concrete view. Once the tombstone
        // bodies are no longer retained, they must not remain as sparse slots.
        source.setRecoveryDemand(false);
        availability.clear();
        remapped.clear();
        QVERIFY(channel.evictPostBody(postId(8)));
        QVERIFY(channel.evictPostBody(postId(9)));
        QCOMPARE(removed.size(), 2);
        QCOMPARE(removed.at(0).at(0).toInt(), 7);
        QCOMPARE(removed.at(1).at(0).toInt(), 7);
        QCOMPARE(removed.at(0).at(1).toInt(), 1);
        QCOMPARE(removed.at(1).at(1).toInt(), 1);
        QVERIFY(availability.isEmpty());
        QVERIFY(remapped.isEmpty());

        // A new root observed while the view is detached must not recreate
        // the removed slots, even though the historical counter includes them.
        channel.total_msg_count_root = 13;
        BackendPost* newest = channel.addPost(rootPost(13));
        QVERIFY(newest);
        emit channel.onNewPost(*newest);
        source.setRecoveryDemand(true);
        QCOMPARE(source.itemCount(), 11);
        const QList<int> expected {1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13};
        for (int index = 0; index < expected.size(); ++index) {
            QCOMPARE(source.postIdAt(index), postId(expected.at(index)));
            QVERIFY(source.isAvailable(index));
        }

        // A live body's eviction is reversible and must retain its identity.
        QVERIFY(channel.evictPostBody(postId(7)));
        QCOMPARE(source.itemCount(), 11);
        QCOMPARE(source.postIdAt(6), postId(7));
        QVERIFY(!source.isAvailable(6));
        QCOMPARE(removed.size(), 2);
        QCOMPARE(availability.size(), 1);

        // A subsequent deletion notification for that nonresident post is
        // final, not a request to keep a tombstone that cannot be displayed.
        channel.deletePost(postId(7));
        QCOMPARE(source.itemCount(), 10);
        QCOMPARE(source.indexOfPost(postId(7)), -1);
        QCOMPARE(source.postIdAt(6), postId(10));
        QCOMPARE(source.postIdAt(9), postId(13));
        QCOMPARE(removed.size(), 3);
        QCOMPARE(removed.last().at(0).toInt(), 6);
        QVERIFY(remapped.isEmpty());
        channel.deletePost(postId(7));
        QCOMPARE(removed.size(), 3);
    }

    void latestResponseDiscoversOldStarterFromMixedTail()
    {
        ChannelServer server;
        server.latest = server.replyIndex = 15;
        server.reportBoundary = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-tail"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(15, timestamp(15)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 10);
        QCOMPARE(source.postIdAt(9), postId(1));
        QCOMPARE(source.postAt(9), channel.postIdToPost.value(postId(1)));
        // A reply proves activity, but no adjacent root in creation order.
        QVERIFY(source.nextRoot(timestamp(1), postId(1)).isEmpty());
        QVERIFY(source.nextRoot(timestamp(14), postId(14)).isEmpty());
        QCOMPARE(source.nextRoot(timestamp(10), postId(10)), postId(11));
        QCOMPARE(source.remainingRoots(9, timestamp(5), timestamp(10), postId(10), {}), quint64(4));
        const QHash<QString, quint64> read{{postId(8), timestamp(8)}, {postId(11), timestamp(11)}};
        QCOMPARE(source.remainingRoots(9, timestamp(5), timestamp(10), postId(10), read), quint64(3));
        QCOMPARE(source.remainingRoots(4, timestamp(10), timestamp(10), postId(10), read), quint64(3));
        QCOMPARE(source.firstRemainingRoot(4, timestamp(10), postId(10), read), postId(12));
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(source.canRequestBeforeFirst());
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 1);
        QTRY_COMPARE(source.itemCount(), 14);
        QCOMPARE(source.postIdAt(13), postId(1));
        QCOMPARE(source.postIdAt(0), postId(2));
        QCOMPARE(server.requests.size(), 2);
        const QUrlQuery older(server.requests.last());
        QCOMPARE(older.queryItemValue("before"), postId(6));
        QCOMPARE(older.queryItemValue("per_page"), QStringLiteral("100"));
        QVERIFY(!source.canRequestBeforeFirst());
        server.latest = 16;
        source.requestRecovery();
        QTRY_COMPARE(source.postIdAt(14), postId(16));
        QTRY_COMPARE(server.requests.size(), 4);
        QCOMPARE(QUrlQuery(server.requests.at(2)).queryItemValue("after"), postId(15));
        QVERIFY(source.isPostPositionAuthoritative(postId(16)));
    }

    void latestResponseBridgesDeferredRecoveryBeforeLiveSuffix()
    {
        ChannelServer server;
        server.latest = 10;
        server.replyIndex = 0;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-reconnect"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(10, timestamp(10)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 10);
        source.setRecoveryDemand(false);
        source.requestRecovery();
        server.latest = 31;
        emit channel.onNewPost(*channel.addPost(rootPost(31)));
        QCOMPARE(source.itemCount(), 11);
        QVERIFY(!source.isPostPositionAuthoritative(postId(31)));
        QVERIFY(source.nextRoot(timestamp(10), postId(10)).isEmpty());
        source.setRecoveryDemand(true);
        QTRY_VERIFY(source.isPostPositionAuthoritative(postId(31)));
        QCOMPARE(QUrlQuery(server.requests.at(1)).queryItemValue("after"), postId(10));
        QCOMPARE(source.itemCount(), 31);
        QCOMPARE(source.nextRoot(timestamp(10), postId(10)), postId(11));
        QCOMPARE(source.nextRoot(timestamp(30), postId(30)), postId(31));
    }

    void latestResponseVisibleReadCoverageAndTombstones()
    {
        SingleAccountTestSession fixture(QStringLiteral("activity-visibility"));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(4, timestamp(4)));
        LatestResponsePostSource source(fixture.account.posts(), channel, [](const BackendPost& p) {
            return shouldShowMainTimelinePost(p.type, p.props.toObject(), QStringLiteral("me"));
        });
        for (int i = 1; i <= 4; ++i) {
            auto data = rootPost(i);
            if (i == 2 || i == 4)
                data.insert("type", "system_join_channel");
            if (i == 4)
                data.insert("props", QJsonObject{{"username", "me"}});
            emit channel.onNewPost(*channel.addPost(data));
        }
        QCOMPARE(source.itemCount(), 4); // Filtering the display is the wrapper's job.
        QCOMPARE(source.nextRoot(timestamp(1), postId(1)), postId(3));
        QCOMPARE(source.firstRemainingRoot(2, timestamp(1), postId(1), {}), postId(3));
        QCOMPARE(source.remainingRoots(3, timestamp(0), timestamp(3), postId(3), {}), quint64(1));
        BackendUser me(QJsonObject{{"id", "self"}});
        me.isLoginUser = true;
        channel.postIdToPost.value(postId(3))->author = &me;
        QCOMPARE(source.firstRemainingRoot(2, timestamp(0), {}, {}), postId(1));
        QSignalSpy removed(&source, &AbstractPostSource::itemsRemoved);
        QSignalSpy remapped(&source, &AbstractPostSource::layoutChanged);
        QVERIFY(channel.evictPostBody(postId(3)));
        channel.deletePost(postId(3));
        QCOMPARE(source.nextRoot(timestamp(1), postId(1)), postId(4));
        QCOMPARE(removed.size(), 1);
        QVERIFY(source.isNewestRoot(timestamp(4), postId(4)));
        channel.deletePost(postId(4));
        QVERIFY(!source.isNewestRoot(timestamp(4), postId(4)));
        QVERIFY(!source.isPostPositionAuthoritative(postId(4)));
        QCOMPARE(removed.size(), 1);
        QVERIFY(channel.evictPostBody(postId(4)));
        QCOMPARE(source.indexOfPost(postId(4)), -1);
        QCOMPARE(removed.size(), 2);
        QCOMPARE(removed.last().at(0).toInt(), 2);
        QCOMPARE(removed.last().at(1).toInt(), 1);
        QVERIFY(remapped.isEmpty());
    }

    void latestResponseConfirmsCachedRowsAndSortsLateStarters()
    {
        SingleAccountTestSession fixture(QStringLiteral("activity-confirm"));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(0, 0));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        auto* root = channel.addPost(rootPost(2));
        root->last_reply_at = timestamp(10);
        QVERIFY(source.adoptNavigationContext(root->id, {root->id}, false, false));
        QVERIFY(!source.isPostPositionAuthoritative(root->id));
        QSignalSpy available(&source, &AbstractPostSource::rangeAvailable);
        QSignalSpy inserted(&source, &AbstractPostSource::itemsInserted);
        QSignalSpy moved(&source, &AbstractPostSource::layoutChanged);
        emit channel.onNewPost(*root);
        QVERIFY(source.isPostPositionAuthoritative(root->id));
        QCOMPARE(available.size(), 1);
        QVERIFY(inserted.isEmpty());
        QVERIFY(moved.isEmpty());
        auto reply = rootPost(10);
        reply.insert("root_id", postId(5));
        emit channel.onNewPost(*channel.addPost(reply));
        QCOMPARE(source.postIdAt(0), postId(5));
        QVERIFY(channel.addPost(rootPost(5)));
        QCOMPARE(source.postIdAt(0), postId(2));
        QCOMPARE(source.postIdAt(1), postId(5));
        QCOMPARE(moved.size(), 1);
    }

    void latestResponseDeletedNonresidentWitness()
    {
        ChannelServer server;
        server.latest = 30;
        server.replyIndex = 18;
        server.reportBoundary = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-delete"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(30, timestamp(30)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 10);
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 1);
        QTRY_COMPARE(source.itemCount(), 29);
        QVERIFY(!channel.postIdToPost.contains(postId(18)));
        QCOMPARE(source.indexOfPost(postId(1)), 16);
        channel.deletePost(postId(18));
        QTRY_COMPARE(source.indexOfPost(postId(1)), 0);
        QCOMPARE(source.itemCount(), 29);
    }

    void latestResponseBoundsReplyDiscovery()
    {
        ChannelServer server;
        server.latest = 100001;
        server.replyStart = 2;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-budget"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(1000000, timestamp(server.latest)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 1);
        QSignalSpy done(&source, &AbstractPostSource::beforeFirstRequestFinished);
        for (int walk = 1; walk <= 2; ++walk) {
            source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, walk);
            QTRY_COMPARE(done.size(), walk);
            QCOMPARE(server.requests.size(), 1 + 5 * walk);
            QCOMPARE(source.itemCount(), 1);
            QCOMPARE(channel.postIdToPost.size(), 11);
            QCOMPARE(channel.replyIds(postId(1)).size(), size_t(10));
            QVERIFY(source.canRequestBeforeFirst());
        }
        QCOMPARE(QUrlQuery(server.requests.at(6)).queryItemValue("before"), postId(99492));
    }

    void latestResponseWheelRenewsBusyEdge()
    {
        ChannelServer server;
        server.latest = 210;
        server.replyStart = 101;
        server.beforeLimit = 0;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-wheel"));
        auto& account = fixture.account;
        QVERIFY(AccountTestSession::seedLoginUser(fixture.backend,
            {{"id", "user"}, {"username", "user_a"}}));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(1000000, timestamp(210)));
        const auto oldMode = account.threadOverride(channel.id);
        const auto restore = qScopeGuard([&] { account.setThreadMode(channel.id, oldMode); });
        account.setThreadMode(channel.id, ThreadDisplayMode::LatestResponse);
        QCOMPARE(account.threadMode(channel.id), ThreadDisplayMode::LatestResponse);
        LatestResponsePostSource source(account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 1);

        ChatArea area(&account, channel, QString(), false);
        QVERIFY(area.latestResponse());
        ChatLogWidget log;
        log.configure(account, area);
        log.resize(480, 400);
        log.setSource(&source);
        log.show();
        QTRY_COMPARE(log.visibleRange().first, 0);
        QTRY_VERIFY(source.canRequestBeforeFirst());
        auto* bar = log.verticalScrollBar();
        bar->setValue(bar->minimum());
        QCOMPARE(bar->value(), bar->minimum());
        const int previous = server.requests.size();
        server.beforeLimit = 25;
        server.holdNextBefore = true;
        const auto wheel = [&log] {
            QWheelEvent event(QPointF(5, 5), QPointF(log.viewport()->mapToGlobal(QPoint(5, 5))),
                              QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(log.viewport(), &event);
        };
        const QRect originalViewport = log.viewport()->geometry();
        wheel();
        QVERIFY(!source.canRequestBeforeFirst());
        auto* toast = log.findChild<QWidget*>("historyLoadingToast");
        QVERIFY(toast && toast->isHidden());
        QTRY_VERIFY(toast->isVisible());
        QVERIFY(server.resumeBefore);
        QVERIFY(toast->testAttribute(Qt::WA_TransparentForMouseEvents));
        QCOMPARE(toast->accessibleName(), QStringLiteral("Loading older messages"));
        QVERIFY(originalViewport.contains(toast->geometry()));
        QCOMPARE(log.viewport()->y(), originalViewport.y());
        QCOMPARE(log.viewport()->height(), originalViewport.height());
        QCOMPARE(bar->value(), -log.defaultItemHeight());
        QCOMPARE(log.indexAtViewportPosition(0), -1);
        QCOMPARE(log.indexAtViewportPosition(log.defaultItemHeight()), 0);
        QCOMPARE(log.itemCount(), 1);
        const auto frame = toast->grab().toImage();
        QTRY_VERIFY(toast->grab().toImage() != frame);
        // Coalesce extra notches while the reply-only pages load.
        wheel();
        wheel();
        server.resumeBefore();
        QTRY_VERIFY(source.canRequestBeforeFirst());
        QCOMPARE(bar->minimum(), 0);
        QVERIFY(toast->isHidden());
        QCOMPARE(server.requests.size(), previous + 5);
        QCOMPARE(source.itemCount(), 26);
        QVERIFY(!channel.postIdToPost.contains(postId(150)));
        QCOMPARE(channel.replyIds(postId(1)).size(), size_t(10));
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 2);
        QTRY_COMPARE(source.itemCount(), 76);
        QVERIFY(toast->isHidden());
        QCOMPARE(server.requests.size(), previous + 7);
        QCOMPARE(source.postIdAt(0), postId(26));
        QCOMPARE(source.postIdAt(75), postId(1));

        // The same wheel stream must advance into the newly loaded rows
        // without waiting for a pause in input.
        const int first = log.visibleRange().first;
        QVERIFY(first > 0);
        QTimer burst;
        burst.setTimerType(Qt::PreciseTimer);
        connect(&burst, &QTimer::timeout, &log, wheel);
        burst.start(1);
        QTRY_VERIFY(log.visibleRange().first < first);
        burst.stop();
    }

    void latestResponsePagesWhileStarterRequestsStall()
    {
        ChannelServer server;
        server.latest = 100;
        server.beforeLimit = 40;
        server.holdStarterRequests = true;
        for (int i = 51; i <= 90; ++i) server.missingStarters.insert(i);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-stalled"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(100, timestamp(100)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 10);
        connect(&source, &AbstractPostSource::itemsInserted, &source, [&](int first, int count) {
            source.requestRange(first, first + count - 1, AbstractPostSource::RequestReason::Scroll, 1);
        });
        QSignalSpy finished(&source, &AbstractPostSource::beforeFirstRequestFinished);
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 1);
        QTRY_COMPARE(server.heldStarters, 4);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 2000);
        QCOMPARE(server.requests.size(), 3);
        QCOMPARE(source.availableIndices().size(), 50);
    }

    void latestResponseCountsLoadedVisibleStarters()
    {
        ChannelServer server;
        server.latest = 210;
        server.beforeLimit = 20;
        for (int i = 141; i <= 200; ++i) server.hidden.insert(i);
        for (int i = 101; i <= 140; ++i) server.missingStarters.insert(i);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-visible"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(210, timestamp(210)));
        QObject owner;
        auto* source = fixture.account.createPostSource(channel, {}, owner, ChannelHistoryMode::Inline, true);
        QVERIFY(source);
        source->authoritativeSource()->setRecoveryDemand(true);
        QTRY_COMPARE(source->itemCount(), 10);
        QSignalSpy finished(source, &AbstractPostSource::beforeFirstRequestFinished);
        source->requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 1);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(server.requests.size(), 6);
        source->requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 2);
        QTRY_COMPARE(finished.size(), 2);
        // Three filtered pages and two placeholder pages precede the first
        // usable roots. The second usable page crosses the 30-root target.
        QCOMPARE(server.requests.size(), 8);
        QCOMPARE(source->postIdAt(0), postId(61));
        QCOMPARE(source->availableIndices().size(), 50);
        QVERIFY(source->canRequestBeforeFirst());
    }

    void latestResponsePagesThroughShortReplyBursts()
    {
        ChannelServer server;
        server.latest = 120;
        server.reportBoundary = true;
        server.replyStart = 50;
        server.beforeLimit = 0;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("activity-burst"));
        fixture.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(120, timestamp(120)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        QTRY_COMPARE(source.itemCount(), 1);
        QSignalSpy finished(&source, &AbstractPostSource::beforeFirstRequestFinished);
        QSignalSpy inserted(&source, &AbstractPostSource::itemsInserted);
        // A response without progress must neither spin nor block the next gesture.
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 1);
        QVERIFY(!source.canRequestBeforeFirst());
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(server.requests.size(), 2);
        QVERIFY(inserted.isEmpty());
        QVERIFY(source.canRequestBeforeFirst());
        server.beforeLimit = 20;
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 2);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(server.requests.size(), 7);
        QCOMPARE(server.requests.at(1), server.requests.at(2));
        QCOMPARE(source.itemCount(), 40);
        QCOMPARE(source.postIdAt(0), postId(11));
        QCOMPARE(source.postIdAt(39), postId(1));
        QCOMPARE(inserted.size(), 2);
        QCOMPARE(inserted.first().at(0).toInt(), 0);
        QCOMPARE(inserted.first().at(1).toInt(), 19);
        QCOMPARE(inserted.last().at(1).toInt(), 20);

        // A pending live reorder must not put older history at the newest edge.
        auto* options = MLOptions::instance();
        const auto previous = options->value<int>(ReorderKey, 1000);
        const auto restore = qScopeGuard([&] { options->setValue(ReorderKey, previous); });
        options->setValue(ReorderKey, 60000);
        for (int i : {11, 12}) {
            auto* root = channel.postIdToPost.value(postId(i));
            QVERIFY(root);
            root->last_reply_at = timestamp(120 + i);
            emit channel.onThreadSummaryChanged(*root);
        }
        source.requestBeforeFirst(AbstractPostSource::RequestReason::Scroll, 3);
        QTRY_COMPARE(finished.size(), 3);
        QCOMPARE(source.postIdAt(0), postId(3));
        QCOMPARE(source.postIdAt(source.itemCount() - 1), postId(11));
        QVERIFY(!source.canRequestBeforeFirst());
    }

    void latestResponseCoalescesReplies()
    {
        SingleAccountTestSession fixture(QStringLiteral("activity-order"));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(0, 0));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        auto* options = MLOptions::instance();
        const auto previous = options->value<int>(ReorderKey, 1000);
        const auto restore = qScopeGuard([&] { options->setValue(ReorderKey, previous); });
        options->setValue(ReorderKey, 100);
        const auto send = [&](int n, int starter) {
            auto post = rootPost(n);
            if (starter) post.insert("root_id", postId(starter));
            auto* body = channel.addPost(post);
            emit channel.onNewPost(*body);
        };
        send(1, 0);
        send(2, 0);
        QSignalSpy moved(&source, &AbstractPostSource::layoutChanged);
        send(3, 1);
        QCOMPARE(source.postIdAt(1), postId(1));
        QCOMPARE(moved.size(), 1);
        send(4, 2);
        send(5, 2);
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.postIdAt(1), postId(1));
        QCOMPARE(moved.size(), 1);
        QTRY_COMPARE(source.postIdAt(1), postId(2));
        QCOMPARE(moved.size(), 2);
        send(6, 1);
        QCOMPARE(moved.size(), 2);
        QTRY_COMPARE(source.indexOfPost(postId(2)), 0);
        QCOMPARE(moved.size(), 3);
        QCOMPARE(source.indexOfPost(postId(3)), -1);
        auto* starter = channel.postIdToPost.value(postId(2));
        starter->last_reply_at = 0;
        fixture.account.posts().ensureLastReplyTime(channel, starter->id, timestamp(7));
        QCOMPARE(moved.size(), 3);
        QTRY_COMPARE(source.postIdAt(1), postId(2));
        QCOMPARE(moved.size(), 4);
        QCOMPARE(source.nextRoot(timestamp(1), postId(1)), postId(2));
        QVERIFY(source.nextRoot(timestamp(2), postId(2)).isEmpty());
    }

    void latestResponseBreaksReadTiesById()
    {
        SingleAccountTestSession fixture(QStringLiteral("activity-tie"));
        BackendChannel channel(fixture.backend.getStorage(), channelJson(2, timestamp(2)));
        LatestResponsePostSource source(fixture.account.posts(), channel);
        emit channel.onNewPost(*channel.addPost(rootPost(2)));
        auto tied = rootPost(8);
        tied.insert("create_at", timestamp(2));
        emit channel.onNewPost(*channel.addPost(tied));
        QVERIFY(source.nextRoot(timestamp(2), postId(2)).isEmpty());
        QVERIFY(!source.isNewestRoot(timestamp(2), postId(2)));
        QVERIFY(source.isNewestRoot(timestamp(2), postId(8)));
    }

    void inlineReplyIsVisibleOnlyInMixedSource()
    {
        SingleAccountTestSession fixture(QStringLiteral("channel-inline"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel channel(backend.getStorage(), channelJson(1, timestamp(1)));
        QVERIFY(channel.addPost(rootPost(1)));
        ChannelPostSource collapsed(account.posts(), channel);
        ChannelPostSource mixed(account.posts(), channel, nullptr, ChannelHistoryMode::Inline);
        auto object = rootPost(2);
        object.insert(QStringLiteral("root_id"), postId(1));
        BackendPost* reply = channel.addPost(object);
        QVERIFY(reply && reply->hidden);
        emit channel.onNewPost(*reply);
        emit channel.onNewPost(*reply);
        QCOMPARE(mixed.itemCount(), 2);
        QCOMPARE(mixed.postIdAt(1), postId(2));
        QVERIFY(mixed.isAvailable(1));
        QCOMPARE(collapsed.itemCount(), 1);
        QCOMPARE(collapsed.indexOfPost(postId(2)), -1);
    }

    void residentBackendEventIsNotAppendedTwice()
    {
        SingleAccountTestSession fixture(QStringLiteral("channel-live-sync"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel channel(
            backend.getStorage(), channelJson(1, timestamp(1)));
        QVERIFY(channel.addPost(rootPost(1)));

        ChannelPostSource source(account.posts(), channel);
        QCOMPARE(source.itemCount(), 1);

        BackendPost* second = channel.addPost(rootPost(2));
        QVERIFY(second);

        emit channel.onNewPost(*second);
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.indexOfPost(second->id), 1);

        // WebSocketEventHandler emits the global notification after the
        // channel-local one for resident posts.
        emit backend.onNewPost(channel, *second);
        QCOMPARE(source.itemCount(), 2);
        QCOMPARE(source.indexOfPost(second->id), 1);
    }
};

QTEST_MAIN(ChannelPostSourceLiveSyncTest)

#include "ChannelPostSourceLiveSyncTest.moc"
