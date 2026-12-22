#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>


#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendLoginData.h"
#include "backend/types/BackendPost.h"
#include "chat-area/ChannelPostSource.h"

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
                    if (query.hasQueryItem(QStringLiteral("after"))) {
                        const QString cursor =
                            query.queryItemValue(QStringLiteral("after"));
                        for (int i = 1; i <= latest; ++i) {
                            if (postId(i) == cursor) {
                                first = i + 1;
                                break;
                            }
                        }
                    } else {
                        first = qMax(1, latest - 9);
                    }
                    QJsonObject posts;
                    QJsonArray order;
                    const int limit = query.queryItemValue(
                        QStringLiteral("per_page")).toInt();
                    int count = 0;
                    for (int i = latest; i >= first && count < limit; --i) {
                        order.append(postId(i));
                        posts.insert(postId(i), rootPost(i));
                        ++count;
                    }
                    const QByteArray json = QJsonDocument(QJsonObject {
                        {QStringLiteral("order"), order},
                        {QStringLiteral("posts"), posts}
                    }).toJson(QJsonDocument::Compact);
                    const QByteArray reply = QByteArrayLiteral(
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                        "Connection: close\r\nContent-Length: ")
                        + QByteArray::number(json.size()) + "\r\n\r\n" + json;
                    socket->write(reply);
                    socket->disconnectFromHost();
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
        QStandardPaths::setTestModeEnabled(true);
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
