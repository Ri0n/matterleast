#include <QtTest>

#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QPointer>
#include <QScrollBar>
#include <QUrl>


#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/UserPreferencesSync.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/events/PostEvent.h"
#include "backend/WebSocketEventHandler.h"
#include "backend/FollowingModel.h"
#include "channel-tree/ChannelQuickList.h"
#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarChannelSources.h"

using namespace Mattermost;

namespace {

BackendChannel* makeChannel(Backend& backend)
{
    Storage& storage = backend.getStorage();
    storage.addUser(QJsonObject {
        {"id", "self"}, {"username", "self"}
    }, true);
    storage.addUser(QJsonObject {
        {"id", "other"}, {"username", "other"}
    });
    auto* team = storage.addTeam(QJsonObject {
        {"id", "team"}, {"name", "team"}, {"display_name", "Team"}
    });
    if (!team) return nullptr;
    return storage.addTeamChannel(*team, QJsonObject {
        {"id", "channel"}, {"team_id", "team"}, {"type", "O"},
        {"name", "engineering"}, {"display_name", "Engineering"},
        {"total_msg_count", 5}, {"total_msg_count_root", 5}
    });
}

void publish(Backend& backend, BackendChannel& channel, const QString& type,
             const QString& username, uint64_t timestamp, bool mentioned = false)
{
    const QJsonObject post {
        {"id", QStringLiteral("post-%1").arg(timestamp)},
        {"channel_id", channel.id},
        {"user_id", "other"},
        {"create_at", double(timestamp)},
        {"type", type},
        {"message", "event"},
        {"props", QJsonObject{{"username", username}}},
        {"_mmqt_current_user_mentioned", mentioned}
    };
    BackendPost eventPost(post, backend.getStorage());
    emit backend.onNewPost(channel, eventPost);
}


class ReadCheckpointHttpServer final : public QTcpServer
{
public:
    int checkpointRequests = 0;
    int viewRequests = 0;
    QList<QJsonObject> viewPayloads;
    int batchRequests = 0;
    QJsonArray batchIds;
    QByteArray batchResponse = R"({"last_viewed_at_times":{"channel":3000}})";

    QPointer<QTcpSocket> checkpointSocket;
    QByteArray checkpointResponse;

    void trace(const char* stage) const
    {
        qInfo() << "Read checkpoint fixture:" << stage
                << "checkpoint requests:" << checkpointRequests
                << "view requests:" << viewRequests
                << "batch requests:" << batchRequests
                << "checkpoint held:" << !checkpointSocket.isNull();
    }

    void releaseCheckpoint()
    {
        trace("release checkpoint");
        if (!checkpointSocket)
            return;
        checkpointSocket->write(checkpointResponse);
        checkpointSocket->disconnectFromHost();
        checkpointSocket.clear();
    }

    ReadCheckpointHttpServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    QByteArray data = socket->property("requestData").toByteArray();
                    data += socket->readAll();
                    socket->setProperty("requestData", data);
                    const int headerEnd = data.indexOf("\r\n\r\n");
                    if (headerEnd < 0 || socket->property("answered").toBool())
                        return;
                    int bodySize = 0;
                    for (const auto& line : data.left(headerEnd).split('\n')) {
                        if (line.toLower().startsWith("content-length:"))
                            bodySize = line.mid(15).trimmed().toInt();
                    }
                    if (data.size() < headerEnd + 4 + bodySize)
                        return;
                    socket->setProperty("answered", true);
                    const QByteArray path = data.split(' ').value(1);
                    const bool checkpoint = path.contains("/set_unread");
                    const bool batch = path.endsWith("/mark_read");
                    if (checkpoint) {
                        ++checkpointRequests;
                    } else if (path.contains("/members/me/view")) {
                        ++viewRequests;
                        viewPayloads.append(QJsonDocument::fromJson(data.mid(headerEnd + 4, bodySize)).object());
                    } else if (batch) {
                        ++batchRequests;
                        batchIds = QJsonDocument::fromJson(data.mid(headerEnd + 4, bodySize)).array();
                    }
                    qInfo() << "Read checkpoint fixture HTTP:" << data.left(data.indexOf("\r\n"))
                            << "body:" << data.mid(headerEnd + 4, bodySize);
                    trace("received request");
                    const QByteArray body = batch ? batchResponse : checkpoint
                        ? QByteArrayLiteral(R"({"channel_id":"channel","last_viewed_at":999,"msg_count":3,"msg_count_root":3,"mention_count":0,"mention_count_root":0})")
                        : QByteArrayLiteral(R"({"status":"OK"})");
                    const QByteArray response = QByteArray(
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                        "Connection: close\r\nContent-Length: ")
                        + QByteArray::number(body.size())
                        + "\r\n\r\n" + body;
                    if (checkpoint) {
                        checkpointSocket = socket;
                        checkpointResponse = response;
                        trace("holding checkpoint response");
                        return;
                    }
                    QTimer::singleShot(0, socket,
                        [socket, response] {
                        socket->write(response);
                        socket->disconnectFromHost();
                    });
                });
            }
        });
    }
};

} // namespace

class SidebarHiddenMembershipUnreadTest final : public QObject
{
    Q_OBJECT
private slots:
    void activityDropsOnlyReadLiveRootsBeforeCountersCatchUp()
    {
        SingleAccountTestSession fixture(QStringLiteral("live-channel"));
        auto& backend = fixture.backend;
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& sidebar = fixture.account.conversations();
        SidebarCategory category;
        category.id = QStringLiteral("joined");
        category.teamId = QStringLiteral("team");
        category.type = QStringLiteral("channels");
        category.channelIds << channel->id;
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        sidebar.applyLocalTeamState(category.teamId, state);
        emit backend.preferences().snapshotReceived(QJsonArray{QJsonObject{
            {"category", "display_settings"}, {"name", "collapsed_reply_threads"}, {"value", "on"}}});
        const QJsonObject member{{"channel_id", channel->id}, {"last_viewed_at", 1000},
                                 {"msg_count", 5}, {"msg_count_root", 5}};
        emit backend.serverChannelActivitySnapshot(QJsonArray{member});
        ChannelQuickList activity;
        activity.setUnreadFilters({false, true, false});
        activity.setAccounts({{fixture.account.id(), &fixture.account}});
        QCOMPARE(activity.topLevelItemCount(), 0);
        const auto live = [&](const QString& id, int at) {
            channel->last_root_post_at = channel->last_post_at = at;
            auto* post = channel->addPost({{"id", id}, {"channel_id", channel->id},
                {"user_id", "other"}, {"create_at", at}, {"message", "Message A"}, {"reply_count", 3}});
            if (post)
                emit backend.onNewPost(*channel, *post);
            return post;
        };
        activity.setRowsActive(false);
        QSignalSpy inserted(activity.model(), &QAbstractItemModel::rowsInserted);
        auto* first = live(QStringLiteral("first"), 2000);
        QVERIFY(first);
        QCOMPARE(activity.unreadCount(), uint32_t(1));
        activity.refresh();
        QCOMPARE(activity.topLevelItemCount(), 0);
        QCOMPARE(inserted.size(), 0);
        activity.setRowsActive(true);
        QCOMPARE(inserted.size(), 1);
        activity.setRowsActive(false);
        activity.setRowsActive(true);
        QCOMPARE(inserted.size(), 1);
        QCOMPARE(activity.topLevelItemCount(), 1);
        QVERIFY(!fixture.account.following().findEntry(channel->id, first->id));
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(1));
        sidebar.observeThreadRoot(*channel, *first);
        QCOMPARE(activity.topLevelItemCount(), 0);
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(0));
        emit backend.onNewPost(*channel, *first);
        emit backend.serverChannelActivitySnapshot(QJsonArray{member});
        QCOMPARE(activity.topLevelItemCount(), 0);
        auto* second = live(QStringLiteral("second"), 3000);
        auto* third = live(QStringLiteral("third"), 3000);
        QVERIFY(second && third);
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(2));
        sidebar.observeThreadRoot(*channel, *third);
        sidebar.observeThreadRoot(*channel, *third);
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(1));
        QCOMPARE(activity.topLevelItemCount(), 1);
        channel->total_msg_count_root = 8;
        emit backend.serverChannelActivitySnapshot(QJsonArray{member});
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(1));
        sidebar.observeThreadRoot(*channel, *second);
        QCOMPARE(activity.topLevelItemCount(), 0);
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(1000));
    }

    void visibleThreadRootOnlyDiscountsItsOwnChannelMessage()
    {
        SingleAccountTestSession fixture(QStringLiteral("sidebar-membership"));
        auto& [manager, account, session, backend] = fixture;
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& sidebar = account.conversations();
        channel->total_msg_count_root = channel->total_msg_count = 15;
        channel->last_root_post_at = channel->last_post_at = 3000;
        emit backend.preferences().snapshotReceived(QJsonArray{QJsonObject{
            {"category", "display_settings"}, {"name", "collapsed_reply_threads"}, {"value", "on"}}});
        const QJsonObject member{{"channel_id", channel->id}, {"last_viewed_at", 1000},
                                 {"msg_count", 5}, {"msg_count_root", 5}};
        emit backend.serverChannelActivitySnapshot(QJsonArray{member});
        QVERIFY(sidebar.usesRootUnreadCounts(*channel));
        BackendPost post(QJsonObject{{"id", "root"}, {"channel_id", channel->id},
            {"user_id", "other"}, {"create_at", 2000}, {"message", "Message A"}}, backend.getStorage());
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(10));
        post.root_id = QStringLiteral("parent");
        sidebar.observeThreadRoot(*channel, post);
        post.root_id.clear();
        post.user_id = QStringLiteral("self");
        sidebar.observeThreadRoot(*channel, post);
        post.user_id = QStringLiteral("other");
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(10));
        sidebar.observeThreadRoot(*channel, post);
        sidebar.observeThreadRoot(*channel, post);
        emit backend.serverChannelActivitySnapshot(QJsonArray{member});
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(9));
        QCOMPARE(sidebar.channelUnreadSpan(*channel, true), uint64_t(10));
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(1000));
        QVERIFY(sidebar.isChannelUnread(*channel));
        sidebar.applyServerPostUnread(channel->id, member);
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(10));
        sidebar.observeThreadRoot(*channel, post);
        emit backend.serverChannelActivitySnapshot(QJsonArray{QJsonObject{
            {"channel_id", channel->id}, {"last_viewed_at", 2000}, {"msg_count", 14}, {"msg_count_root", 14}}});
        sidebar.observeThreadRoot(*channel, post);
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(1));
        post.id = QStringLiteral("last");
        post.create_at = 3000;
        sidebar.observeThreadRoot(*channel, post);
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel), uint64_t(0));
        QVERIFY(!sidebar.isChannelUnread(*channel));
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(2000));
    }

    void invisibleMembershipEventDoesNotCreateUnread_data()
    {
        QTest::addColumn<QString>("type");
        QTest::newRow("join") << QStringLiteral("system_join_channel");
        QTest::newRow("leave") << QStringLiteral("system_leave_channel");
        QTest::newRow("add") << QStringLiteral("system_add_to_channel");
        QTest::newRow("remove") << QStringLiteral("system_remove_from_channel");
        QTest::newRow("join-team") << QStringLiteral("system_join_team");
        QTest::newRow("legacy") << QStringLiteral("system_join_leave");
    }

    void invisibleMembershipEventDoesNotCreateUnread()
    {
        QFETCH(QString, type);
        SingleAccountTestSession fixture(QStringLiteral("sidebar-membership"));
        auto& [manager, account, session, backend] = fixture;
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& sidebar = account.conversations();

        // Even if the websocket mentions flag were set accidentally, an event
        // not visible in the timeline cannot create unread or mention state.
        publish(backend, *channel, type, QStringLiteral("other"), 2000, true);
        QVERIFY(!sidebar.isChannelUnread(*channel));
        QVERIFY(!sidebar.hasUnreadMention(channel->id));

        // A real post immediately afterwards must still create unread.
        publish(backend, *channel, QString(), QStringLiteral("other"), 3000);
        QVERIFY(sidebar.isChannelUnread(*channel));
    }

    void membershipEventAboutCurrentUserIsStillVisible()
    {
        SingleAccountTestSession fixture(QStringLiteral("sidebar-membership"));
        auto& [manager, account, session, backend] = fixture;
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& sidebar = account.conversations();
        publish(backend, *channel, QStringLiteral("system_join_channel"),
                QStringLiteral("self"), 2000);
        QVERIFY(sidebar.isChannelUnread(*channel));
    }

    void readCheckpointFollowedByFullReadPreservesServerOrder()
    {
        ReadCheckpointHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        SingleAccountTestSession fixture(QStringLiteral("sidebar-membership"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);
        channel->last_post_at = 2000;
        auto& sidebar = account.conversations();
        QSignalSpy rewinds(&sidebar,
                           &ConversationsManager::channelUnreadRewound);

        bool checkpointFinished = false;
        bool checkpointSucceeded = false;
        server.trace("sending partial checkpoint");
        sidebar.checkpointChannelRead(channel->id, QStringLiteral("post-next"),
            [&](bool success) {
            checkpointFinished = true;
            checkpointSucceeded = success;
            server.trace(success ? "checkpoint callback succeeded" : "checkpoint callback failed");
        });
        QTRY_COMPARE(server.checkpointRequests, 1);
        QVERIFY(server.checkpointSocket);
        QVERIFY(!checkpointFinished);

        // A newer full read takes priority, including when the originating
        // viewport has disappeared before the partial request completes.
        server.trace("sending full read while checkpoint held");
        sidebar.markChannelViewedLocally(*channel);
        backend.markChannelAsViewed(*channel);
        QTRY_COMPARE(server.viewRequests, 1);
        // A CRT-capable client acknowledges only the channel unread domain.
        // The server otherwise clears all followed threads in that channel.
        QCOMPARE(server.viewPayloads.constFirst(), (QJsonObject {
            {"channel_id", channel->id}, {"collapsed_threads_supported", true}}));
        server.trace("first full read received");

        // The server may deliver post_unread before the REST response. An
        // echo of our own partial checkpoint is not a manual unread action.
        sidebar.applyServerPostUnread(channel->id, QJsonObject {
            {"channel_id", channel->id},
            {"post_id", "post-next"},
            {"last_viewed_at", 999.0},
            {"msg_count", 3},
            {"msg_count_root", 3},
            {"mention_count", 0},
            {"mention_count_root", 0}
        });
        server.trace("applied checkpoint websocket echo");
        QCOMPARE(rewinds.count(), 0);
        QVERIFY(!checkpointFinished);
        QCOMPARE(server.viewRequests, 1);
        QVERIFY(server.checkpointSocket);
        server.releaseCheckpoint();

        QTRY_VERIFY(checkpointFinished);
        QVERIFY(checkpointSucceeded);
        QTRY_COMPARE(server.viewRequests, 2);
        QCOMPARE(server.viewPayloads.constLast(), server.viewPayloads.constFirst());
        server.trace("corrective full read received");
        QTRY_COMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(2000));
    }

    void bulkReadOvertakesPartialCheckpoint()
    {
        ReadCheckpointHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("batch-checkpoint"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        channel->last_root_post_at = channel->last_post_at = 2000;
        auto& sidebar = fixture.account.conversations();
        const auto next = QStringLiteral("post-next");
        bool partial = false;
        sidebar.checkpointChannelRead(channel->id, next, [&](bool ok) { partial = ok; });
        QTRY_VERIFY(server.checkpointSocket);
        bool bulk = false;
        sidebar.markChannelsRead({channel->id}, [&](bool ok) { bulk = ok; });
        QTRY_VERIFY(bulk);
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(3000));
        server.releaseCheckpoint();
        QTRY_VERIFY(partial);
        QTRY_COMPARE(server.viewRequests, 1);
        sidebar.applyServerPostUnread(channel->id, QJsonObject {
            {"post_id", next}, {"last_viewed_at", 999}, {"msg_count", 3}, {"msg_count_root", 3}
        });
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(3000));
        QCOMPARE(sidebar.channelUnreadMessageCount(*channel, true), uint64_t(0));

        // A deliberate rewind to the same post must still be honored.
        bool manual = false;
        sidebar.markPostUnread(next, [&](bool ok) { manual = ok; });
        QTRY_VERIFY(server.checkpointSocket);
        server.releaseCheckpoint();
        QTRY_VERIFY(manual);
        QCOMPARE(sidebar.channelLastViewedTime(channel->id), uint64_t(999));
    }

    void bulkReadReconcilesOnlyAcknowledgedAccountAndPreservesNewerActivity()
    {
        ReadCheckpointHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession first(QStringLiteral("first"));
        SingleAccountTestSession second(QStringLiteral("second"));
        first.backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(first.backend);
        auto* other = makeChannel(second.backend);
        QVERIFY(channel && other);
        auto& sidebar = first.account.conversations();
        auto& following = first.account.following();
        publish(first.backend, *channel, {}, QStringLiteral("other"), 2000, true);
        publish(second.backend, *other, {}, QStringLiteral("other"), 2000, true);
        channel->last_post_at = 2000;
        channel->last_root_post_at = 2000;
        QVERIFY(sidebar.isChannelUnread(*channel));
        QVERIFY(following.findEntry(channel->id, QStringLiteral("post-2000")));

        bool finished = false;
        bool success = false;
        const auto done = [&](bool ok) { finished = true; success = ok; };
        // The explicit operation uses the existing account-owned batch endpoint.
        sidebar.markChannelsRead({channel->id}, done);
        QTRY_VERIFY(finished);
        QVERIFY(success);
        QCOMPARE(server.batchRequests, 1);
        QCOMPARE(server.batchIds, QJsonArray{channel->id});
        QVERIFY(!sidebar.isChannelUnread(*channel));
        QVERIFY(!following.findEntry(channel->id, QStringLiteral("post-2000")));
        QVERIFY(second.account.conversations().isChannelUnread(*other));
        QVERIFY(second.account.following().findEntry(other->id, QStringLiteral("post-2000")));

        // A response for the earlier server boundary must not clear newer activity.
        publish(first.backend, *channel, {}, QStringLiteral("other"), 4000, true);
        channel->last_post_at = 4000;
        channel->last_root_post_at = 4000;
        finished = false;
        sidebar.markChannelsRead({channel->id}, done);
        QTRY_VERIFY(finished);
        QVERIFY(success);
        QVERIFY(sidebar.isChannelUnread(*channel));
        QVERIFY(following.findEntry(channel->id, QStringLiteral("post-4000")));

        // An incomplete acknowledgement is not success and must not clear rows.
        server.batchResponse = R"({"last_viewed_at_times":{}})";
        finished = false;
        sidebar.markChannelsRead({channel->id}, done);
        QTRY_VERIFY(finished);
        QVERIFY(!success);
        QVERIFY(sidebar.isChannelUnread(*channel));
    }

    void postedMentionMetadataIsRecipientSpecific()
    {
        SingleAccountTestSession fixture(QStringLiteral("sidebar-membership"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& following = account.following();

        // Exercise the actual posted WebSocket event -> BackendPost ->
        // Following/Attention path, not a separately implemented parser.
        WebSocketEventHandler handler(backend);
        bool observedMention = false;
        int delivered = 0;
        connect(&backend, &Backend::onNewPost, &backend,
                [&](BackendChannel& receivedChannel, const BackendPost& post) {
            if (receivedChannel.id == channel->id) {
                observedMention = post.currentUserMentioned;
                ++delivered;
            }
        });

        const QJsonObject broadcast {
            {"channel_id", channel->id},
        };
        const auto send = [&](const QString& id, const QJsonValue& mentions,
                              bool expectedMention) {
            QJsonObject post {
                {"id", id}, {"channel_id", channel->id},
                {"user_id", "other"}, {"root_id", ""},
                {"create_at", 1000.0 + delivered},
                {"message", "plain post without @mentions"},
            };
            QJsonObject data {
                {"post", QString::fromUtf8(
                     QJsonDocument(post).toJson(QJsonDocument::Compact))},
                {"mentions", mentions},
            };
            const PostEvent event(data, broadcast);
            const int before = delivered;
            handler.handleEvent(event);
            QCOMPARE(delivered, before + 1);
            QCOMPARE(observedMention, expectedMention);
            const auto* synthetic = following.findEntry(channel->id, id);
            QCOMPARE(synthetic != nullptr, expectedMention);
            if (synthetic) {
                QVERIFY(synthetic->synthetic);
                QCOMPARE(synthetic->channelId, channel->id);
            }
        };

        // A JSON-encoded empty array is a nonempty string, but not an @mention.
        send(QStringLiteral("no-tags"), QStringLiteral("[]"), false);
        // Mentioning somebody else does not put the post in my Attention.
        send(QStringLiteral("tags-other"),
             QStringLiteral("[\"other\"]"), false);
        // Both wire formats, array and JSON-encoded string, identify only
        // the current logged-in user's own ID.
        send(QStringLiteral("tags-self"), QStringLiteral("[\"self\"]"), true);
        send(QStringLiteral("tags-many"),
             QJsonArray {QStringLiteral("other"), QStringLiteral("self")}, true);
        // Invalid/missing mention metadata must not synthesize attention.
        send(QStringLiteral("invalid-mentions"),
             QStringLiteral("not json"), false);
        send(QStringLiteral("missing-mentions"), QJsonValue(), false);

        // A real mention in a post already behind the read watermark is
        // still recipient-specific, but does not create fresh Attention.
        account.conversations().applyServerChannelViewed(*channel, 2000);
        const auto sendAlreadyRead = [&](const QString& postId,
                                         const QString& authorId,
                                         double createAt) {
            const QJsonObject post {
                {"id", postId}, {"channel_id", channel->id},
                {"user_id", authorId}, {"root_id", ""},
                {"create_at", createAt}, {"message", "@self"},
            };
            const QJsonObject data {
                {"post", QString::fromUtf8(
                     QJsonDocument(post).toJson(QJsonDocument::Compact))},
                {"mentions", QStringLiteral("[\"self\"]")},
            };
            const int before = delivered;
            handler.handleEvent(PostEvent(data, broadcast));
            QCOMPARE(delivered, before + 1);
            QVERIFY(observedMention);
            QVERIFY(!following.findEntry(channel->id, postId));
        };
        sendAlreadyRead(QStringLiteral("late-old-post"),
                        QStringLiteral("other"), 1500);
        // Self-authored posts must not create Attention even when metadata
        // somehow includes the current account in its recipients.
        sendAlreadyRead(QStringLiteral("own-post"),
                        QStringLiteral("self"), 3000);
    }

    void unknownMentionCountDoesNotInventAttentionNavigation()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& sidebar = account.conversations();

        SidebarCategory category;
        category.id = QStringLiteral("joined");
        category.teamId = QStringLiteral("team");
        category.type = QStringLiteral("channels");
        category.channelIds << channel->id;
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        sidebar.applyLocalTeamState(category.teamId, state);

        // The mention is reported by authoritative per-channel metadata,
        // but no corresponding post body has been delivered to Following.
        // This happens after startup/reconnect or for cold channels.
        publish(backend, *channel, QString(), QStringLiteral("other"), 1000);
        sidebar.setChannelMentioned(channel->id, true);
        QVERIFY(sidebar.isChannelUnread(*channel));
        QVERIFY(sidebar.hasUnreadMention(channel->id));

        ChannelQuickList unread;
        uint32_t attentionCount = 0;
        connect(&unread, &ChannelQuickList::attentionCountChanged, &unread,
                [&](uint32_t count) { attentionCount = count; });
        unread.setAccounts({{account.id(), &account}});

        auto countRows = [channel](const SidebarTreeView& list, int kind) {
            int count = 0;
            for (int i = 0; i < list.topLevelItemCount(); ++i) {
                const SidebarTreeNode* item = list.topLevelItem(i);
                if (item->data(SidebarItem::ChannelIdRole).toString() == channel->id
                    && item->data(SidebarItem::KindRole).toInt() == kind) {
                    ++count;
                }
            }
            return count;
        };

        // A mention counter alone has no concrete target post. Attention
        // must not pretend that the first unread channel message is the
        // mention; the channel still belongs in Unread.
        QCOMPARE(attentionCount, 0u);
        QCOMPARE(countRows(unread, SidebarItem::Thread), 0);
        QCOMPARE(countRows(unread, SidebarItem::Channel), 1);

        // When the exact mentioned root post becomes known, Attention
        // acquires one per-post entry with a real post ID.
        publish(backend, *channel, QString(), QStringLiteral("other"), 2000, true);
        QCOMPARE(attentionCount, 1u);
        QCOMPARE(countRows(unread, SidebarItem::Channel), 1);
        QCOMPARE(countRows(unread, SidebarItem::Thread), 1);
        QCOMPARE(unread.topLevelItem(0)->data(SidebarItem::KindRole).toInt(),
                 int(SidebarItem::Thread));
        unread.setUnreadFilters({false, false, false});
        QCOMPARE(countRows(unread, SidebarItem::Thread), 1);
        QCOMPARE(countRows(unread, SidebarItem::Channel), 0);
        unread.setUnreadFilters({true, true, false});

        QVERIFY(unread.activateItem(unread.topLevelItem(0)));
        // Once the mention is acknowledged, no mention-specific Attention
        // entry remains, but a separate unread channel post still exists.
        sidebar.setChannelMentioned(channel->id, false);
        account.following().acknowledgeVisibleSyntheticMention(
            channel->id, QStringLiteral("post-2000"));
        QCOMPARE(attentionCount, 0u);
        QVERIFY(!account.following().findEntry(channel->id, QStringLiteral("post-2000")));
        QCOMPARE(countRows(unread, SidebarItem::Thread), 1);
        QVERIFY(unread.openItemInTab(unread.topLevelItem(0)));
        QCOMPARE(attentionCount, 0u);
        QCOMPARE(countRows(unread, SidebarItem::Channel), 1);
    }

    void mentionedChannelRemainsInUnreadProjectionWhileUnread()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);

        auto& sidebar = account.conversations();
        SidebarCategory category;
        category.id = QStringLiteral("joined");
        category.teamId = QStringLiteral("team");
        category.type = QStringLiteral("channels");
        category.channelIds << channel->id;
        SidebarTeamState state;
        state.categories.insert(category.id, category);
        state.order << category.id;
        sidebar.applyLocalTeamState(category.teamId, state);

        ChannelQuickList unread;
        unread.setAccounts({{account.id(), &account}});
        auto countRows = [&unread, channel](bool thread) {
            int count = 0;
            for (int i = 0; i < unread.topLevelItemCount(); ++i) {
                const auto* item = unread.topLevelItem(i);
                if (item->data(SidebarItem::ChannelIdRole).toString() == channel->id
                    && (item->data(SidebarItem::KindRole).toInt()
                        == (thread ? SidebarItem::Thread : SidebarItem::Channel))) {
                    ++count;
                }
            }
            return count;
        };

        QCOMPARE(countRows(false), 0);
        // A normal unread message makes the Channels row bold and adds the
        // corresponding Unread row via the same ConversationsManager authority.
        publish(backend, *channel, QString(), QStringLiteral("other"), 1000);
        QVERIFY(sidebar.isChannelTracked(channel->id));
        QVERIFY(sidebar.isChannelUnread(*channel));
        QCOMPARE(countRows(false), 1);

        // A mention creates a separate synthetic Following post, keyed by
        // t:<postId>, not a c:<channelId> Following conversation. It must not
        // suppress the still-unread channel's own row.
        publish(backend, *channel, QString(), QStringLiteral("other"), 2000, true);
        QVERIFY(sidebar.hasUnreadMention(channel->id));
        QVERIFY(sidebar.isChannelUnread(*channel));
        QCOMPARE(countRows(false), 1);
        QCOMPARE(countRows(true), 1);

        // Clicking/acknowledging that particular mention removes its
        // Following post, not the unrelated unread channel conversation.
        account.following().acknowledgeVisibleSyntheticMention(
            channel->id, QStringLiteral("post-2000"));
        QCOMPARE(countRows(true), 0);
        QCOMPARE(countRows(false), 1);
        QVERIFY(sidebar.isChannelUnread(*channel));

        // Showing just Channels must not require an active Following entry.
        UnreadViewFilters filters;
        filters.following = false;
        unread.setUnreadFilters(filters);
        QCOMPARE(countRows(false), 1);
        QCOMPARE(countRows(true), 0);

        filters.channels = false;
        unread.setUnreadFilters(filters);
        QCOMPARE(countRows(false), 0);
        filters.channels = true;
        unread.setUnreadFilters(filters);
        QCOMPARE(countRows(false), 1);

        // The row must disappear when the shared read authority actually
        // acknowledges the channel, not when a single mention is opened.
        sidebar.markChannelViewedLocally(*channel);
        QVERIFY(!sidebar.isChannelUnread(*channel));
        QCOMPARE(countRows(false), 0);
    }

    void singleReadDoesNotReconcileUnrelatedConversations()
    {
        SingleAccountTestSession fixture(QStringLiteral("account-a"));
        auto& [manager, account, session, backend] = fixture;
        auto* ordinary = makeChannel(backend);
        auto& storage = backend.getStorage();
        auto* first = storage.addGroupChannel({{"id", "group-a"}, {"type", "G"},
            {"display_name", "Group A"}, {"last_post_at", 1000}});
        auto* second = storage.addGroupChannel({{"id", "group-b"}, {"type", "G"},
            {"display_name", "Group B"}, {"last_post_at", 2000}});
        QVERIFY(ordinary && first && second);
        auto& sidebar = account.conversations();
        auto& model = account.following();
        sidebar.applyServerPostUnread(first->id, {{"channel_id", first->id}});
        sidebar.applyServerPostUnread(second->id, {{"channel_id", second->id}});
        QVERIFY(model.findEntry(first->id));
        QVERIFY(model.findEntry(second->id));
        model.markPostUnread(second->id, {}, QStringLiteral("marker"), 1900);
        model.markPostUnread(first->id, QStringLiteral("thread"), QStringLiteral("reply"), 900);
        const auto other = *model.findEntry(second->id);
        // Hold back B's notification. An accidental catalog scan would pick
        // up B's new timestamp while applying A's acknowledgement.
        second->last_post_at = 4000;
        QSignalSpy changes(&model, &FollowingModel::changed);
        sidebar.markChannelViewedLocally(*first);
        QVERIFY(!model.findEntry(first->id));
        QVERIFY(model.findEntry(first->id, QStringLiteral("thread")));
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes.first().first().toString(), first->id);
        emit backend.serverChannelViewed(*first, 1000);
        emit backend.onChannelViewed(*first);
        model.reconcileReadCheckpoint(sidebar, *first, {}, 0);
        emit sidebar.explicitChannelReadAcknowledged(first->id, 1000);
        QCOMPARE(changes.size(), 1);
        QVERIFY(!sidebar.unreadCandidates().contains(first->id));
        QVERIFY(sidebar.unreadCandidates().contains(second->id));
        QVERIFY(model.findEntry(second->id));
        QCOMPARE(model.findEntry(second->id)->lastReplyAt, other.lastReplyAt);
        QCOMPARE(model.findEntry(second->id)->attentionSince, other.attentionSince);
        QCOMPARE(model.findEntry(second->id)->firstUnreadPostId, QStringLiteral("marker"));

        SidebarChannelSources sources;
        QVERIFY(sources.attach(account, backend));
        QSignalSpy directChanges(&sources, &SidebarChannelSources::directConversationsChanged);
        QSignalSpy posts(&sources, &SidebarChannelSources::channelPostActivity);
        publish(backend, *ordinary, {}, QStringLiteral("other"), 3000);
        QCOMPARE(posts.size(), 1);
        sidebar.markChannelViewedLocally(*ordinary);
        QCOMPARE(posts.size(), 1);
        QCOMPARE(directChanges.size(), 0);
        QCOMPARE(changes.size(), 1);

        emit sidebar.channelActivityChanged(second->id);
        QCOMPARE(changes.size(), 2);
        QCOMPARE(directChanges.size(), 1);
        QCOMPARE(model.findEntry(second->id)->lastReplyAt, uint64_t(4000));
        second->last_post_at = 5000;
        sidebar.synchronizeChannelActivity();
        QCOMPARE(model.findEntry(second->id)->lastReplyAt, uint64_t(5000));
        QVERIFY(changes.last().first().toString().isEmpty());
    }

    void readDirectConversationsStaySortedByLastMessage()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        QVERIFY(makeChannel(backend));
        auto& storage = backend.getStorage();
        auto* older = storage.addGroupChannel(QJsonObject{
            {"id", "older-group"}, {"type", "G"}, {"name", "older"},
            {"display_name", "Older"}, {"last_post_at", 1000}});
        auto* newer = storage.addGroupChannel(QJsonObject{
            {"id", "newer-group"}, {"type", "G"}, {"name", "newer"},
            {"display_name", "Newer"}, {"last_post_at", 2000}});
        QVERIFY(older && newer);
        auto& sidebar = account.conversations();
        sidebar.markChannelViewedLocally(*older);
        sidebar.markChannelViewedLocally(*newer);

        ChannelQuickList unread;
        unread.setAccounts({{account.id(), &account}});
        auto rowFor = [&unread](const QString& id) {
            for (int i = 0; i < unread.topLevelItemCount(); ++i) {
                if (unread.topLevelItem(i)->data(SidebarItem::ChannelIdRole).toString() == id)
                    return i;
            }
            return -1;
        };
        QVERIFY(rowFor(newer->id) >= 0);
        QVERIFY(rowFor(older->id) > rowFor(newer->id));
        QVERIFY(!unread.topLevelItem(rowFor(newer->id))->data(SidebarItem::UnreadRole).toBool());
        unread.releaseSelectionRetention();
        unread.refresh();
        QVERIFY(rowFor(older->id) > rowFor(newer->id));

        unread.setUnreadFilters({true, false, false, false});
        QCOMPARE(rowFor(newer->id), -1);
        unread.setUnreadFilters({false, false, false, true});
        QVERIFY(rowFor(older->id) > rowFor(newer->id));
        unread.setUnreadFilters({false, false, false, false});
        sidebar.applyServerPostUnread(newer->id, {{"channel_id", newer->id}});
        unread.refresh();
        QVERIFY(rowFor(newer->id) >= 0);
        QCOMPARE(rowFor(older->id), -1);
        QVERIFY(unread.topLevelItem(rowFor(newer->id))->data(SidebarItem::UnreadRole).toBool());
    }

    void activityExpandsDirectHistoryWithoutChangingChannels()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture"));
        auto& [manager, account, session, backend] = fixture;
        QVERIFY(makeChannel(backend));
        auto& sidebar = account.conversations();
        for (int i = 0; i < 70; ++i) {
            const auto id = QStringLiteral("group-%1").arg(i);
            auto* channel = backend.getStorage().addGroupChannel({
                {"id", id}, {"type", "G"}, {"name", id}, {"display_name", id}, {"last_post_at", 1000 + i}});
            QVERIFY(channel);
            sidebar.markChannelViewedLocally(*channel);
        }
        const auto initial = sidebar.visibleDirectConversationIds(nullptr, false);
        QVERIFY(initial.size() < 70);
        ChannelQuickList activity;
        activity.setUnreadFilters({false, false, false, true});
        activity.setAccounts({{account.id(), &account}});
        activity.resize(300, 200);
        activity.show();
        QTRY_COMPARE(activity.topLevelItemCount(), int(initial.size()));
        QTRY_VERIFY(activity.verticalScrollBar()->maximum() > 0);
        QTest::keyClick(&activity, Qt::Key_End);
        QTRY_VERIFY(activity.topLevelItemCount() > initial.size());
        QCOMPARE(sidebar.visibleDirectConversationIds(nullptr, false), initial);
        activity.resetHistory();
        QCOMPARE(activity.topLevelItemCount(), int(initial.size()));
    }

    void meaningfulSystemChangeIsNotSuppressed()
    {
        SingleAccountTestSession fixture(QStringLiteral("sidebar-membership"));
        auto& [manager, account, session, backend] = fixture;
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& sidebar = account.conversations();
        publish(backend, *channel, QStringLiteral("system_header_change"),
                QStringLiteral("other"), 2000);
        QVERIFY(sidebar.isChannelUnread(*channel));
    }
};

QTEST_MAIN(SidebarHiddenMembershipUnreadTest)
#include "SidebarHiddenMembershipUnreadTest.moc"
