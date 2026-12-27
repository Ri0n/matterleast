#include <QtTest>
#include <QPushButton>

#include <QBuffer>
#include <QImage>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextBrowser>
#include <QTextCursor>
#include <QLabel>
#include <QLayout>
#include <QPixmap>
#include <QTcpServer>
#include <QTcpSocket>

#include "backend/Backend.h"
#include "AccountTestSession.h"
#include "FakeMattermostServer.h"
#include "backend/NetworkRequest.h"
#include <memory>
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "AvatarTestData.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendUser.h"
#include "chat-area/ChatArea.h"
#include "chat-area/post/PostWidget.h"
#include "chat-area/post/ThreadSummaryWidget.h"
#include "chat-area/post/MessageContentWidget.h"
#include "info-dialogs/UserProfileDialog.h"
#include "application/UserProfileModel.h"
#include "application/ComposerQuoteModel.h"
#include "ui/PresenceAvatarLabel.h"

using namespace Mattermost;

namespace {

const QString kUserId = QStringLiteral("profile-recovery-user-id");

QJsonObject userJson()
{
    return QJsonObject {
        {QStringLiteral("id"), kUserId},
        {QStringLiteral("username"), QStringLiteral("retried.author")},
        {QStringLiteral("first_name"), QStringLiteral("Resolved")},
        {QStringLiteral("last_name"), QStringLiteral("Author")},
        {QStringLiteral("last_picture_update"), 1},
    };
}

class ProfileServer : public QTcpServer {
public:
    int requests = 0;
    bool failFirst = true;
    int omitFirst = 0;

    ProfileServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QTcpSocket::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    QByteArray bytes = socket->property("httpBuffer").toByteArray();
                    bytes += socket->readAll();
                    socket->setProperty("httpBuffer", bytes);
                    if (!bytes.contains("\r\n\r\n")
                        || socket->property("replied").toBool()) {
                        return;
                    }
                    socket->setProperty("replied", true);
                    const bool batch = bytes.startsWith("POST /api/v4/users/ids ");
                    if (batch)
                        ++requests;
                    const bool fail = batch && failFirst && requests == 1;
                    const QByteArray body = fail
                        ? QByteArrayLiteral("temporary error")
                        : QJsonDocument(batch && requests > omitFirst
                            ? QJsonArray { userJson() } : QJsonArray {}).toJson(QJsonDocument::Compact);
                    const QByteArray status = fail
                        ? QByteArrayLiteral("503 Service Unavailable")
                        : QByteArrayLiteral("200 OK");
                    socket->write("HTTP/1.1 " + status
                        + "\r\nContent-Type: application/json"
                        + "\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(body.size())
                        + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

BackendPost makePost(Storage& storage)
{
    return BackendPost(QJsonObject {
        {QStringLiteral("id"), QStringLiteral("aaaaabbbbbcccccdddddeeeee1")},
        {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
        {QStringLiteral("user_id"), kUserId},
        {QStringLiteral("create_at"), 1791534000000.0},
        {QStringLiteral("message"), QStringLiteral("A message from this user")},
    }, storage);
}

} // namespace

class UserProfileRecoveryTest : public QObject {
    Q_OBJECT

private slots:
    void customProfileFieldsRespectServerVisibilityAndOrder()
    {
        const QJsonArray fields{
            QJsonObject{{"id", "b"}, {"name", "division"}, {"attrs", QJsonObject{{"display_name", "Division"}, {"sort_order", 2}}}},
            QJsonObject{{"id", "a"}, {"name", "Location"}, {"attrs", QJsonObject{{"sort_order", 1}}}},
            QJsonObject{{"id", "hidden"}, {"name", "Hidden"}, {"attrs", QJsonObject{{"visibility", "hidden"}}}},
            QJsonObject{{"id", "always"}, {"name", "Always"}, {"attrs", QJsonObject{{"visibility", "always"}, {"sort_order", 3}}}},
            QJsonObject{{"id", "empty"}, {"name", "Empty"}},
            QJsonObject{{"id", "selection"}, {"name", "Selection"}, {"type", "multiselect"},
                {"attrs", QJsonObject{{"sort_order", 4}, {"options", QJsonArray{
                    QJsonObject{{"id", "x"}, {"name", "One"}}, QJsonObject{{"id", "y"}, {"name", "Two"}}}}}}}
        };
        const auto rows = UserProfileService::profileAttributes(fields,
            QJsonObject{{"a", "City"}, {"b", "Engineering"}, {"hidden", "Private"},
                {"selection", QJsonArray{"x", "y"}}});
        QCOMPARE(rows.size(), 4);
        QCOMPARE(rows.at(0).toMap().value("label").toString(), QStringLiteral("Location"));
        QCOMPARE(rows.at(1).toMap().value("label").toString(), QStringLiteral("Division"));
        QCOMPARE(rows.at(2).toMap().value("value").toString(), QString());
        QCOMPARE(rows.at(3).toMap().value("value").toString(), QStringLiteral("One, Two"));
    }

    void encodedAvatarBudgetUsesLeastRecentlyDemandedPayload()
    {
        Storage storage;
        AvatarService avatars(storage);
        const auto red = makeAvatarTestData(Qt::red, 24);
        const auto blue = makeAvatarTestData(Qt::blue, 24);
        const auto green = makeAvatarTestData(Qt::green, 24);
        auto addUser = [&](const QString& id, const AvatarData& data) {
            auto* user = storage.addUser(QJsonObject{{"id", id}, {"last_picture_update", 1}});
            user->avatar = data;
            user->avatar_picture_update = 1;
            return user;
        };
        auto* first = addUser(QStringLiteral("avatar-lru-first"), red);
        auto* second = addUser(QStringLiteral("avatar-lru-second"), blue);
        auto* third = addUser(QStringLiteral("avatar-lru-third"), green);
        const qint64 budget = qMax(qint64(red.bytes().size() + blue.bytes().size()),
                                   qint64(red.bytes().size() + green.bytes().size()));
        avatars.setEncodedByteBudget(budget);
        QVERIFY(!avatarPixmap(second->avatar).isNull());
        avatars.ensureAvatar(*first);
        avatars.ensureAvatar(*second);
        avatars.ensureAvatar(*first);
        QSignalSpy evicted(second, &BackendUser::onAvatarChanged);
        avatars.ensureAvatar(*third);
        QVERIFY(first->avatar.hasEncodedBytes());
        QVERIFY(!second->avatar.hasEncodedBytes());
        QVERIFY(third->avatar.hasEncodedBytes());
        QCOMPARE(second->avatar.contentDigest(), blue.contentDigest());
        QVERIFY(!avatarPixmap(second->avatar).isNull());
        QCOMPARE(evicted.count(), 0);
        QCOMPARE(avatars.residentEncodedBytes(), qint64(red.bytes().size() + green.bytes().size()));
        QVERIFY(avatars.residentEncodedBytes() <= budget);
        // Oversized admissions must not evict the rest of the working set.
        const auto large = makeAvatarTestData(Qt::yellow, 256);
        QVERIFY(qint64(large.bytes().size()) > budget);
        auto* oversized = addUser(QStringLiteral("avatar-lru-oversized"), large);
        avatars.ensureAvatar(*oversized);
        QVERIFY(!oversized->avatar.hasEncodedBytes());
        QVERIFY(first->avatar.hasEncodedBytes());
        QVERIFY(third->avatar.hasEncodedBytes());
        QCOMPARE(avatars.residentEncodedBytes(), qint64(red.bytes().size() + green.bytes().size()));
        storage.reset();
        QCOMPARE(avatars.residentEncodedBytes(), qint64(0));
    }

    void avatarRequestsCoalesceAndIgnoreStaleReplies()
    {
        QList<QPair<QTcpSocket*, QByteArray>> requests;
        QTcpServer server;
        // Qt may open idle TCP connections speculatively. Count complete
        // HTTP requests, not the transport's connection pool.
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (server.hasPendingConnections()) {
                auto* socket = server.nextPendingConnection();
                const auto readRequest = [&requests, socket] {
                    if (socket->property("requestReceived").toBool())
                        return;
                    auto bytes = socket->property("requestBytes").toByteArray();
                    bytes += socket->readAll();
                    socket->setProperty("requestBytes", bytes);
                    if (!bytes.contains("\r\n\r\n"))
                        return;
                    socket->setProperty("requestReceived", true);
                    requests.append(qMakePair(socket, bytes.left(bytes.indexOf("\r\n"))));
                };
                connect(socket, &QTcpSocket::readyRead, socket, readRequest);
                readRequest();
            }
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* user = backend.getStorage().addUser(userJson());
        QVERIFY(user);

        AvatarService avatars(backend);
        QSignalSpy changed(user, &BackendUser::onAvatarChanged);
        avatars.ensureAvatar(*user);
        avatars.ensureAvatar(*user);
        avatars.ensureAvatar(*user);

        QTRY_COMPARE(requests.size(), 1);
        auto* oldSocket = requests.at(0).first;
        QVERIFY(requests.at(0).second.startsWith(
            "GET /api/v4/users/" + kUserId.toUtf8() + "/image?_=1 "));

        // Request the new revision while the old one is outstanding.
        // Qt's HTTP scheduler may serialize background requests, so do not
        // require two concurrent TCP connections to the same origin.
        auto updatedProfile = userJson();
        updatedProfile.insert(QStringLiteral("last_picture_update"), 2);
        QCOMPARE(backend.getStorage().addUser(updatedProfile), user);
        avatars.ensureAvatar(*user);

        // Reply to the stale request first. The user must not be marked as
        // having a current avatar just because some image bytes arrived.
        const auto reply = [](QTcpSocket* socket, const QColor& color) {
            QImage image(24, 24, QImage::Format_ARGB32);
            image.fill(color);
            QByteArray bytes;
            QBuffer buffer(&bytes);
            if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
                return false;
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                          "Connection: close\r\nContent-Length: "
                          + QByteArray::number(bytes.size()) + "\r\n\r\n" + bytes);
            socket->disconnectFromHost();
            return true;
        };
        QVERIFY(reply(oldSocket, Qt::red));
        QTRY_COMPARE(requests.size(), 2);
        auto* newSocket = requests.at(1).first;
        QVERIFY(requests.at(1).second.startsWith(
            "GET /api/v4/users/" + kUserId.toUtf8() + "/image?_=2 "));
        QVERIFY(reply(newSocket, Qt::blue));

        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(user->avatar_picture_update, uint64_t(2));
        QVERIFY(!user->avatar.isNull());
        QCOMPARE(avatarPixmap(user->avatar).toImage().pixelColor(0, 0), QColor(Qt::blue));

        // Subsequent requests should now use the same already-loaded revision.
        avatars.ensureAvatar(*user);
        avatars.ensureAvatar(*user);
        // Give the transport a chance to dispatch any erroneous duplicate.
        // A single processEvents() cannot observe asynchronous socket I/O.
        QTest::qWait(100);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(requests.size(), 2);
    }

    void usernameLookupCoalescesAndRespectsAccountScope()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto& service = UserProfileService::instance(backend);
        int callbacks = 0;
        const auto complete = [&](const BackendUser* user) {
            QVERIFY(user);
            QCOMPARE(user->getDisplayName(), QStringLiteral("Resolved Author"));
            ++callbacks;
        };
        service.ensureUserByUsername(QStringLiteral("retried.author"), complete);
        service.ensureUserByUsername(QStringLiteral("RETRIED.AUTHOR"), complete);
        service.ensureUserByUsername(QStringLiteral("retried.author"));
        QTRY_VERIFY(server.hasPendingConnections());
        auto* socket = server.nextPendingConnection();
        QTRY_VERIFY(socket->canReadLine());
        QVERIFY(socket->readLine().startsWith("GET /api/v4/users/username/retried.author "));
        const auto body = QJsonDocument(userJson()).toJson(QJsonDocument::Compact);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                      "Connection: close\r\nContent-Length: " + QByteArray::number(body.size())
                      + "\r\n\r\n" + body);
        socket->disconnectFromHost();
        QTRY_COMPARE(callbacks, 2);
        service.ensureUserByUsername(QStringLiteral("RETRIED.AUTHOR"), complete);
        QCOMPARE(callbacks, 3);
        QVERIFY(!server.hasPendingConnections());
        Backend other;
        QVERIFY(!other.getStorage().getUserByUsername(QStringLiteral("retried.author")));
    }

    void profileStartupDoesNotLoadAvatars()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* user = backend.getStorage().addUser(userJson(), true);
        QVERIFY(user);

        UserProfileService::instance(backend).clear();
        QTRY_VERIFY(server.hasPendingConnections());
        auto* socket = server.nextPendingConnection();
        QTRY_VERIFY(socket->canReadLine());
        QVERIFY(socket->readLine().startsWith("POST /api/v4/users/status/ids "));
        const QByteArray body = QJsonDocument(QJsonArray{QJsonObject{
            {QStringLiteral("user_id"), user->id},
            {QStringLiteral("status"), QStringLiteral("online")},
        }}).toJson(QJsonDocument::Compact);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                      "Connection: close\r\nContent-Length: "
                      + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
        QTRY_COMPARE(user->status, QStringLiteral("online"));
        QVERIFY(user->avatar.isNull());
        QVERIFY(!backend.findChild<AvatarService*>(QString(), Qt::FindDirectChildrenOnly));
        QVERIFY(!server.hasPendingConnections());
    }

    void avatarServiceDestructionFencesAvatarReply()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* user = backend.getStorage().addUser(userJson());
        QVERIFY(user);

        auto owner = std::make_unique<AvatarService>(backend);
        QPointer<AvatarService> service(owner.get());
        QVERIFY(!service->parent());

        QSignalSpy changed(user, &BackendUser::onAvatarChanged);
        service->ensureAvatar(*user);
        QTRY_VERIFY(server.hasPendingConnections());
        auto* socket = server.nextPendingConnection();
        QTRY_VERIFY(socket->canReadLine());
        QVERIFY(socket->readLine().startsWith("GET /api/v4/users/"));

        // Simulate the application retiring a presentation before it resets
        // the corresponding Backend. The shared HTTP transport stays alive.
        owner.reset();
        QVERIFY(service.isNull());
        const auto image = makeAvatarTestData(Qt::blue, 24);
        const auto& bytes = image.bytes();
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                      "Connection: close\r\nContent-Length: "
                      + QByteArray::number(bytes.size()) + "\r\n\r\n" + bytes);
        socket->disconnectFromHost();

        // Complete a subsequent request on the same transport as a fence for
        // the outstanding callback instead of relying on a sleep.
        bool drained = false;
        NetworkRequest fence(backend.networkSession(), QStringLiteral("users/fence"));
        backend.httpTransport().get(fence, HttpResponseCallback(
            [&](QByteArray) { drained = true; }));
        QTRY_VERIFY(server.hasPendingConnections());
        auto* fenceSocket = server.nextPendingConnection();
        QTRY_VERIFY(fenceSocket->canReadLine());
        QVERIFY(fenceSocket->readLine().startsWith("GET /api/v4/users/fence "));
        fenceSocket->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                           "Connection: close\r\n\r\n{}");
        fenceSocket->disconnectFromHost();
        QTRY_VERIFY(drained);
        QCOMPARE(changed.count(), 0);
        QVERIFY(user->avatar.isNull());
    }

    void rejectedAvatarKeepsOldRevisionAndRetries()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* user = backend.getStorage().addUser(userJson());
        QVERIFY(user);
        user->avatar = makeAvatarTestData(Qt::red, 24);
        QVERIFY(!user->avatar.isNull());
        user->avatar_picture_update = 1;
        user->last_picture_update = 2;
        const auto oldDigest = user->avatar.contentDigest();
        QSignalSpy changed(user, &BackendUser::onAvatarChanged);

        const auto reply = [](QTcpSocket* socket, const QByteArray& bytes) {
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                          "Connection: close\r\nContent-Length: "
                          + QByteArray::number(bytes.size()) + "\r\n\r\n" + bytes);
            socket->disconnectFromHost();
        };
        AvatarService avatars(backend);
        avatars.ensureAvatar(*user);
        QTRY_VERIFY(server.hasPendingConnections());
        auto* rejected = server.nextPendingConnection();
        QTRY_VERIFY(rejected->canReadLine());
        QVERIFY(rejected->readLine().startsWith(
            "GET /api/v4/users/" + kUserId.toUtf8() + "/image?_=2 "));
        reply(rejected, QByteArrayLiteral("not an image"));

        QTRY_VERIFY(server.hasPendingConnections());
        QCOMPARE(changed.count(), 0);
        QCOMPARE(user->avatar_picture_update, uint64_t(1));
        QCOMPARE(user->avatar.contentDigest(), oldDigest);
        auto* retry = server.nextPendingConnection();
        QTRY_VERIFY(retry->canReadLine());
        QVERIFY(retry->readLine().startsWith(
            "GET /api/v4/users/" + kUserId.toUtf8() + "/image?_=2 "));
        const auto newAvatar = makeAvatarTestData(Qt::blue, 24);
        QVERIFY(!newAvatar.isNull());
        reply(retry, newAvatar.bytes());
        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(user->avatar_picture_update, uint64_t(2));
        QCOMPARE(user->avatar.contentDigest(), newAvatar.contentDigest());
    }

    void exhaustedAvatarRetriesOnlyBlockTheFailedRevision()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* user = backend.getStorage().addUser(userJson());
        QVERIFY(user);
        AvatarService avatars(backend);
        avatars.ensureAvatar(*user);
        for (int i = 0; i < 3; ++i) {
            QTRY_VERIFY(server.hasPendingConnections());
            auto* socket = server.nextPendingConnection();
            QTRY_VERIFY(socket->canReadLine());
            QVERIFY(socket->readLine().contains("/image?_=1 "));
            socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            socket->disconnectFromHost();
        }
        QTest::qWait(100);
        avatars.ensureAvatar(*user);
        ++user->last_picture_update;
        avatars.ensureAvatar(*user);
        QTRY_VERIFY(server.hasPendingConnections());
        auto* current = server.nextPendingConnection();
        QTRY_VERIFY(current->canReadLine());
        QVERIFY(current->readLine().contains("/image?_=2 "));
    }

    void ownEmojiOnlyCustomStatusAppearsOnPostHeader()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        const QJsonObject customStatus {
            {QStringLiteral("emoji"), QStringLiteral("coffee")},
            {QStringLiteral("text"), QString()},
            {QStringLiteral("expires_at"), QStringLiteral("0001-01-01T00:00:00Z")}
        };
        QJsonObject ownProfile = userJson();
        ownProfile.insert(QStringLiteral("props"), QJsonObject {
            {QStringLiteral("customStatus"), QString::fromUtf8(
                QJsonDocument(customStatus).toJson(QJsonDocument::Compact))}
        });
        BackendUser* user = backend.getStorage().addUser(ownProfile, true);
        QVERIFY(user);
        user->status = QStringLiteral("online");
        user->avatar = makeAvatarTestData(Qt::blue, 24);
        QVERIFY(!user->avatar.isNull());
        user->avatar_picture_update = user->last_picture_update;

        auto postOwner = std::make_shared<BackendPost>(makePost(backend.getStorage()));
        auto& post = *postOwner;
        QCOMPARE(post.author.data(), user);
        PostWidget widget(account, post, nullptr, nullptr);
        widget.resize(650, 160);
        widget.show();
        QCoreApplication::processEvents();

        auto* emoji = widget.findChild<QLabel*>(
            QStringLiteral("authorCustomStatusEmoji"));
        QVERIFY(emoji);
        QVERIFY(emoji->isVisible());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QVERIFY(!emoji->pixmap().isNull());
#else
        QVERIFY(!emoji->pixmap(Qt::ReturnByValue).isNull());
#endif
        user->props.customStatus = {};
        emit user->onCustomStatusChanged();
        QVERIFY(emoji->isHidden());
    }

    void sharedComposerQuoteKeepsAccountAndChannelScope()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("quote-first"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("quote-second"));
        const auto makeChannel = [](Account& account, const QString& name) {
            account.storage()->addUser(QJsonObject{{"id", "self"}, {"username", "self"}}, true);
            return account.storage()->addGroupChannel(QJsonObject{{"id", "quote-channel"},
                {"type", "G"}, {"name", name}, {"display_name", name}});
        };
        auto* channelA = makeChannel(first, QStringLiteral("First"));
        auto* channelB = makeChannel(second, QStringLiteral("Second"));
        QVERIFY(channelA && channelB);
        const auto add = [](BackendChannel& channel, const QString& text) {
            return channel.addPost(QJsonObject{{"id", "quoted-id"}, {"channel_id", channel.id},
                {"message", text}, {"create_at", 1000}, {"update_at", 1000}});
        };
        auto* postA = add(*channelA, QStringLiteral("A"));
        auto* postB = add(*channelB, QStringLiteral("B"));
        QVERIFY(postA && postB);
        ComposerQuoteModel quote;
        quote.setTarget(first, *channelA, postA->id);
        QCOMPARE(quote.post(), postA);
        quote.setTarget(first, *channelB, postB->id);
        QVERIFY(!quote.post());
        quote.setTarget(second, *channelB, postB->id);
        QCOMPARE(quote.post(), postB);
        quote.clear();
        QVERIFY(!quote.post());
        quote.setTarget(first, *channelA, postA->id);
        emit first.retainedDataClearing();
        QVERIFY(!quote.post());
    }

    void sharedProfileModelKeepsAccountAndObservationScope()
    {
        AccountManager manager;
        auto& first = AccountTestSession::createAccount(manager, QStringLiteral("profile-first"));
        auto& second = AccountTestSession::createAccount(manager, QStringLiteral("profile-second"));
        const auto selfId = QStringLiteral("self");
        for (auto* account : {&first, &second})
            QVERIFY(account->storage()->addUser(QJsonObject{{"id", selfId}, {"username", "self"}}, true));
        auto* firstUser = first.storage()->addUser(userJson());
        auto other = userJson();
        other.insert(QStringLiteral("username"), QStringLiteral("other-account"));
        auto* secondUser = second.storage()->addUser(other);
        QVERIFY(firstUser && secondUser);
        auto* channel = first.storage()->addDirectChannel(QJsonObject{
            {"id", "first-dm"}, {"type", "D"}, {"name", selfId + QStringLiteral("__") + kUserId}});
        QVERIFY(channel);
        UserProfileModel model;
        QSignalSpy actions(&model, &UserProfileModel::actionFinished);
        QSignalSpy destinations(&model, &UserProfileModel::conversationReady);
        model.open(first, kUserId);
        QCOMPARE(model.user(), firstUser);
        QVERIFY(!model.online());
        QVERIFY(model.canOpenConversation());
        const auto revision = model.revision();
        emit secondUser->onStatusChanged();
        QCOMPARE(model.revision(), revision);
        emit firstUser->onStatusChanged();
        QCOMPARE(model.revision(), revision + 1);
        model.setAvailability(QStringLiteral("peer-status"), QStringLiteral("online"));
        QCOMPARE(actions.size(), 1);
        QVERIFY(!actions.last().at(3).toBool());

        // Quick closes the profile synchronously upon action completion.
        // Confirm that the resolved destination retains its original identity.
        connect(&model, &UserProfileModel::actionFinished, &model,
            [&model](const QString&, const QString&, const QString&, bool success, const QString&) {
                if (success) model.clear();
            });
        model.requestConversation(QStringLiteral("existing-dm"));
        QCOMPARE(actions.size(), 2);
        QVERIFY(actions.last().at(3).toBool());
        QCOMPARE(destinations.size(), 1);
        QCOMPARE(destinations.last().at(0).toString(), first.id());
        QCOMPARE(destinations.last().at(1).toString(), channel->id);
        QVERIFY(model.details().isEmpty());

        model.open(second, kUserId);
        QCOMPARE(model.user(), secondUser);
        QVERIFY(!model.canOpenConversation());
        QCOMPARE(model.details().value("username").toString(), QStringLiteral("other-account"));
        const auto secondRevision = model.revision();
        emit firstUser->onStatusChanged();
        QCOMPARE(model.revision(), secondRevision);
        model.clear();
        const auto closed = model.revision();
        emit secondUser->onStatusChanged();
        QCOMPARE(model.revision(), closed);
    }

    void profileDialogRebindsToReplacementSession()
    {
        AccountManager manager;
        auto& account = AccountTestSession::createAccount(manager, QStringLiteral("profile-fixture"));
        auto session = AccountTestSession::create(account);
        auto* user = account.storage()->addUser(userJson(), true);
        QVERIFY(user);
        UserProfileDialog dialog(account, *user);
        auto* message = dialog.findChild<QPushButton*>(QStringLiteral("messageButton"));
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("customStatusText"));
        QVERIFY(message && status);
        QVERIFY(message->isEnabled());

        session.reset();
        QVERIFY(!message->isEnabled());
        session = AccountTestSession::create(account);
        QVERIFY(message->isEnabled());

        // No user status signal: the replacement service must drive this
        // already materialized dialog's refresh.
        user->props.customStatus.emoji = QStringLiteral("coffee");
        user->props.customStatus.text = QStringLiteral("Reconnected");
        QVERIFY(status->text() != QStringLiteral("Reconnected"));
        emit UserProfileService::instance(*session).profileResolved(user->id);
        QCOMPARE(status->text(), QStringLiteral("Reconnected"));
    }

    void lateProfileUpdatesAlreadyVisibleAuthor()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        auto postOwner = std::make_shared<BackendPost>(makePost(backend.getStorage()));
        auto& post = *postOwner;
        QCOMPARE(post.author.data(), nullptr);

        PostWidget widget(account, post, nullptr, nullptr);
        auto* label = widget.findChild<QLabel*>(QStringLiteral("authorName"));
        QVERIFY(label);
        QCOMPARE(label->text(), kUserId);

        BackendUser* user = backend.getStorage().addUser(userJson());
        QVERIFY(user);
        user->avatar = makeAvatarTestData(Qt::blue, 24);
        QVERIFY(!user->avatar.isNull());
        user->avatar_picture_update = user->last_picture_update;
        auto& profiles = UserProfileService::instance(backend);

        emit profiles.profileResolved(kUserId);

        QCOMPARE(post.author.data(), user);
        QCOMPARE(label->text(), QStringLiteral("Resolved Author"));
        auto* avatar = widget.findChild<QLabel*>(QStringLiteral("authorAvatar"));
        QVERIFY(avatar);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QVERIFY(!avatar->pixmap().isNull());
#else
        QVERIFY(!avatar->pixmap(Qt::ReturnByValue).isNull());
#endif

        // The same widget must also update if a later profile refresh renames
        // an already known user (without changing the post identity).
        backend.getStorage().addUser(QJsonObject {
            {QStringLiteral("id"), kUserId},
            {QStringLiteral("username"), QStringLiteral("retried.author")},
            {QStringLiteral("first_name"), QStringLiteral("Updated")},
            {QStringLiteral("last_name"), QStringLiteral("Author")},
            {QStringLiteral("last_picture_update"), 1},
        });
        emit profiles.profileResolved(kUserId);
        QCOMPARE(label->text(), QStringLiteral("Updated Author"));
    }

    void matchingSenderNameStillBindsLateAvatar()
    {
        SingleAccountTestSession fixture(QStringLiteral("late-avatar"));
        auto& [manager, account, session, backend] = fixture;
        auto post = std::make_shared<BackendPost>(makePost(backend.getStorage()));
        post->sender_name = QStringLiteral("Resolved Author");
        PostWidget widget(account, *post, nullptr, nullptr);
        auto* author = backend.getStorage().addUser(userJson());
        QVERIFY(author);
        // The service fills the canonical post before notifying the view.
        post->author = author;
        emit UserProfileService::instance(backend).profileResolved(kUserId);
        author->avatar = makeAvatarTestData(Qt::blue, 24);
        author->avatar_picture_update = author->last_picture_update;
        emit author->onAvatarChanged();
        auto* avatar = widget.findChild<QLabel*>(QStringLiteral("authorAvatar"));
        QVERIFY(avatar);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QVERIFY(!avatar->pixmap().isNull());
#else
        QVERIFY(!avatar->pixmap(Qt::ReturnByValue).isNull());
#endif
    }

    void missingThreadParticipantDoesNotReenterRefresh()
    {
        ProfileServer server;
        server.failFirst = false;
        server.omitFirst = 2;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("thread-participants"));
        auto& backend = fixture.backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto& storage = backend.getStorage();
        auto* known = storage.addUser({{"id", "known"}, {"username", "known"}}, true);
        QVERIFY(known);
        known->avatar = makeAvatarTestData(Qt::blue, 24);
        auto* channel = storage.addGroupChannel({{"id", "group"}, {"type", "G"}, {"name", "group"}});
        QVERIFY(channel);
        auto* root = channel->addPost({
            {"id", "root"}, {"channel_id", channel->id}, {"user_id", known->id},
            {"message", "Example"}, {"create_at", 1}, {"reply_count", 2},
            {"participants", QJsonArray{known->id, kUserId}}});
        QVERIFY(root);
        auto& profiles = UserProfileService::instance(backend);
        bool failed = false;
        profiles.ensureUser(kUserId, [&](const BackendUser* user) { failed = !user; });
        QTRY_VERIFY(failed);
        QCOMPARE(server.requests, 2);

        // Scrolling back to this root creates a summary during cooldown.
        ThreadSummaryWidget summary(&backend, *channel, *root, nullptr, nullptr);
        auto* row = static_cast<QWidget&>(summary).layout();
        QVERIFY(row);
        const int initial = row->count();
        QVERIFY(initial >= 2);
        auto* first = qobject_cast<QLabel*>(row->itemAt(0)->widget());
        QVERIFY(first);
        summary.refresh();
        QCOMPARE(row->count(), initial);
        QCOMPARE(row->itemAt(0)->widget(), static_cast<QWidget*>(first));
        QCOMPARE(server.requests, 2);

        // Another view can still resolve the participant without recreating the row.
        profiles.ensureUser(kUserId, {}, true);
        QTRY_COMPARE(row->count(), initial + 1);
        QCOMPARE(server.requests, 3);
        auto* second = row->itemAt(0)->widget();
        QCOMPARE(row->itemAt(1)->widget(), static_cast<QWidget*>(first));
        known->avatar = makeAvatarTestData(Qt::red, 24);
        emit known->onAvatarChanged();
        QCOMPARE(row->itemAt(0)->widget(), second);
        QCOMPARE(row->itemAt(1)->widget(), static_cast<QWidget*>(first));
        QCOMPARE(first->pixmap(Qt::ReturnByValue).toImage().pixelColor(8, 8), QColor(Qt::red));

        // A live reply promotes the existing participant ahead of the sample.
        QVERIFY(channel->addPost({{"id", "reply"}, {"channel_id", channel->id},
                                  {"root_id", root->id}, {"user_id", known->id}, {"create_at", 2}}));
        QCOMPARE(row->itemAt(0)->widget(), static_cast<QWidget*>(first));
        QCOMPARE(row->itemAt(1)->widget(), second);
    }

    void visiblePostRecoversMissingProfile_data()
    {
        QTest::addColumn<bool>("retryByClick");
        QTest::newRow("omitted-once") << false;
        QTest::newRow("click-after-omissions") << true;
    }

    void visiblePostRecoversMissingProfile()
    {
        QFETCH(bool, retryByClick);
        ProfileServer server;
        server.failFirst = false;
        server.omitFirst = retryByClick ? 2 : 1;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        SingleAccountTestSession fixture(QStringLiteral("live-post"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto post = std::make_shared<BackendPost>(makePost(backend.getStorage()));
        PostWidget widget(account, *post, nullptr, nullptr);
        widget.show();
        auto* label = widget.findChild<QLabel*>(QStringLiteral("authorName"));
        auto* avatar = widget.findChild<QLabel*>(QStringLiteral("authorAvatar"));
        QVERIFY(label && avatar);
        QCOMPARE(label->text(), kUserId);

        bool finished = false;
        UserProfileService::instance(backend).ensureUser(kUserId,
            [&](const BackendUser*) { finished = true; });
        QTRY_VERIFY(finished);
        QCOMPARE(server.requests, 2);
        if (retryByClick) {
            QVERIFY(!post->author);
            // Rematerializing a row must not start another retry sequence.
            bool suppressed = false;
            UserProfileService::instance(backend).ensureUser(kUserId,
                [&](const BackendUser* user) { suppressed = !user; });
            QVERIFY(suppressed);
            QTest::mouseClick(avatar, Qt::LeftButton);
            QTest::mouseClick(avatar, Qt::LeftButton);
            QTRY_COMPARE(widget.findChildren<UserProfileDialog*>().size(), 1);
            QCOMPARE(server.requests, 3);
        }
        QCOMPARE(label->text(), QStringLiteral("Resolved Author"));
        auto* author = backend.getStorage().getUserById(kUserId);
        QVERIFY(author && post->author == author);
        author->avatar = makeAvatarTestData(Qt::blue, 24);
        author->avatar_picture_update = author->last_picture_update;
        emit author->onAvatarChanged();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QVERIFY(!avatar->pixmap().isNull());
#else
        QVERIFY(!avatar->pixmap(Qt::ReturnByValue).isNull());
#endif
    }

    void chatHeaderTracksInterfaceFont()
    {
        SingleAccountTestSession fixture(QStringLiteral("header-font"));
        QVERIFY(AccountTestSession::seedLoginUser(fixture.backend, {{"id", "local-user"}, {"username", "local"}}));
        auto* channel = fixture.backend.getStorage().addGroupChannel(
            QJsonObject{{"id", "channel-a"}, {"type", "G"}, {"display_name", "Channel A"}});
        QVERIFY(channel);
        ChatArea area(&fixture.account, *channel, QString(), false);
        auto* title = area.findChild<QLabel*>(QStringLiteral("titleLabel"));
        QVERIFY(title);
        QVERIFY(title->font().bold());
        for (const int points : {9, 15, 9}) {
            QFont interfaceFont = area.font();
            interfaceFont.setPointSize(points);
            area.setFont(interfaceFont);
            QCOMPARE(title->font().pointSize(), points + 2);
            QVERIFY(title->font().bold());
        }
        QFont pixels = area.font();
        pixels.setPixelSize(14);
        area.setFont(pixels);
        QCOMPARE(title->font().pixelSize(), 17);
    }

    void directChatSubscribesToLatePeerPresence()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        auto& storage = backend.getStorage();
        const QString selfId = QStringLiteral("local-user");
        QVERIFY(storage.addUser({{QStringLiteral("id"), selfId},
                                 {QStringLiteral("username"), QStringLiteral("local")}}, true));
        auto* channel = storage.addDirectChannel({
            {QStringLiteral("id"), QStringLiteral("dm")},
            {QStringLiteral("type"), QStringLiteral("D")},
            {QStringLiteral("name"), selfId + QStringLiteral("__") + kUserId},
        });
        QVERIFY(channel);
        QCOMPARE(channel->name, kUserId);
        QCOMPARE(channel->display_name, kUserId);
        ChatArea area(&account, *channel, QString(), false);
        auto* title = area.findChild<QLabel*>(QStringLiteral("titleLabel"));
        QVERIFY(title);
        QCOMPARE(title->text(), kUserId);
        auto* avatar = area.findChild<PresenceAvatarLabel*>(QStringLiteral("userAvatar"));
        QVERIFY(avatar);
        const auto avatarImage = [avatar] {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            return avatar->pixmap().toImage();
#else
            return avatar->pixmap(Qt::ReturnByValue).toImage();
#endif
        };

        auto* peer = storage.addUser(userJson());
        QVERIFY(peer);
        peer->avatar = makeAvatarTestData(Qt::blue, 32);
        QVERIFY(!peer->avatar.isNull());
        peer->avatar_picture_update = peer->last_picture_update;
        peer->status = QStringLiteral("online");
        emit UserProfileService::instance(backend).profileResolved(kUserId);
        QCOMPARE(channel->display_name, QStringLiteral("Resolved Author"));
        QCOMPARE(title->text(), channel->display_name);
        auto renamed = userJson();
        renamed.insert(QStringLiteral("first_name"), QStringLiteral("Renamed"));
        QCOMPARE(storage.addUser(renamed), peer);
        emit UserProfileService::instance(backend).profileResolved(kUserId);
        QCOMPARE(channel->display_name, QStringLiteral("Renamed Author"));
        QCOMPARE(title->text(), channel->display_name);
        const QImage online = avatarImage();
        QVERIFY(!online.isNull());
        avatar->setStatus(QStringLiteral("online"));
        QCOMPARE(avatarImage(), online);

        peer->status = QStringLiteral("away");
        emit peer->onStatusChanged();
        const QImage away = avatarImage();
        QVERIFY(away != online);
        avatar->setStatus(QStringLiteral("away"));
        QCOMPARE(avatarImage(), away);
    }

    void statusQueueResetDropsOldWaiters()
    {
        Test::FakeMattermostServer server("self");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(server.origin());
        auto* user = backend.getStorage().addUser(userJson());
        QVERIFY(user);
        auto& profiles = UserProfileService::instance(backend);
        int completed = 0;
        profiles.ensureStatuses({user->id}, [&] { ++completed; });
        profiles.clear();
        profiles.ensureStatuses({user->id}, [&] { ++completed; });
        QTRY_COMPARE(completed, 1);
        QCOMPARE(server.statusRequests, 1);
    }

    void statusBurstsSharePagesAndCoolDownMissingIds()
    {
        Test::FakeMattermostServer server("self");
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        backend.networkSession().setHost(server.origin());
        auto& profiles = UserProfileService::instance(backend);
        QStringList ids;
        for (int i = 0; i < 201; ++i) {
            const auto id = QStringLiteral("peer-%1").arg(i);
            ids.append(id);
            QVERIFY(backend.getStorage().addUser({{"id", id}, {"username", id}}));
            if (i)
                server.presenceRows.append(QJsonObject{{"user_id", id}, {"status", "online"}});
        }
        int completed = 0;
        for (int i = 0; i < 20; ++i)
            profiles.ensureStatuses({ids[0], ids[0]}, [&] { ++completed; });
        profiles.ensureStatuses(ids, [&] { ++completed; });
        for (const auto& id : ids)
            profiles.ensureStatuses({id});

        QTRY_COMPARE(completed, 21);
        QCOMPARE(server.statusRequests, 2);
        for (int i = 1; i < ids.size(); ++i)
            QCOMPARE(backend.getStorage().getUserById(ids[i])->status, QStringLiteral("online"));

        profiles.ensureStatuses({ids[0]}, [&] { ++completed; });
        QCOMPARE(completed, 22);
        // A successful peer remains refreshable during the failed peer's pause.
        profiles.ensureStatuses({ids[0], ids[1]}, [&] { ++completed; });
        QTRY_COMPARE(completed, 23);
        QCOMPARE(server.statusRequests, 3);
        QCOMPARE(backend.getStorage().getUserById(ids[0])->statusRevision, quint64(1));
    }

    void lateStatusResponseDoesNotOverrideRealtimePresence()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* peer = backend.getStorage().addUser(userJson());
        QVERIFY(peer);
        peer->status = QStringLiteral("away");
        bool statusFetched = false;
        UserProfileService::instance(backend).ensureStatuses({peer->id}, [&] {
            statusFetched = true;
        });

        QTRY_VERIFY(server.hasPendingConnections());
        auto* socket = server.nextPendingConnection();
        QTRY_VERIFY(socket->bytesAvailable() > 0);
        QVERIFY(socket->readAll().startsWith("POST /api/v4/users/status/ids"));

        bool joined = false;
        const auto revision = peer->statusRevision;
        UserProfileService::instance(backend).ensureStatuses({peer->id}, [&] { joined = true; });
        QCOMPARE(peer->statusRevision, revision);
        QVERIFY(!joined);

        WebSocketEventHandler handler(backend);
        handler.handleEvent(StatusChangeEvent({{QStringLiteral("user_id"), peer->id},
                                                {QStringLiteral("status"), QStringLiteral("online")}}, {}));
        QCOMPARE(peer->status, QStringLiteral("online"));

        const auto body = QJsonDocument(QJsonArray{QJsonObject{
            {QStringLiteral("user_id"), peer->id},
            {QStringLiteral("status"), QStringLiteral("offline")},
        }}).toJson(QJsonDocument::Compact);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                      "Connection: close\r\nContent-Length: " + QByteArray::number(body.size())
                      + "\r\n\r\n" + body);
        socket->disconnectFromHost();
        QTRY_VERIFY(statusFetched);
        QVERIFY(joined);
        QCOMPARE(peer->status, QStringLiteral("online"));
    }

    void dottedMentionsRemainClickableAfterBodyRebuild()
    {
        SingleAccountTestSession fixture(QStringLiteral("post-widget-fixture"));
        auto& [manager, account, session, backend] = fixture;
        BackendUser* author = backend.getStorage().addUser(userJson());
        QVERIFY(author);
        auto postOwner = std::make_shared<BackendPost>(BackendPost(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("aaaaabbbbbcccccdddddeeeee2")},
            {QStringLiteral("channel_id"), QStringLiteral("cccccccccccccccccccccccccc")},
            {QStringLiteral("user_id"), kUserId},
            {QStringLiteral("create_at"), 1791534000000.0},
            {QStringLiteral("message"),
             QStringLiteral("Hello @retried.author and @second.user.")},
        }, backend.getStorage()));
        auto& post = *postOwner;

        PostWidget widget(account, post, nullptr, nullptr);
        widget.resize(700, 220);
        widget.show();
        QCoreApplication::processEvents();

        auto* content = widget.findChild<MessageContentWidget*>();
        QVERIFY(content);
        auto* firstBrowser = content->findChild<QTextBrowser*>(
            QStringLiteral("messageRichText"));
        QVERIFY(firstBrowser);

        // An attachment/emoji/font refresh recreates all QTextBrowser children.
        // Mention formatting and click handlers must be restored every time.
        content->setInlineAttachmentContext({}, {});
        auto* browser = content->findChild<QTextBrowser*>(
            QStringLiteral("messageRichText"));
        QVERIFY(browser);
        const QList<QPair<QString, QString>> mentions{
            {QStringLiteral("retried.author"), QStringLiteral("@Resolved Author")},
            {QStringLiteral("second.user"), QStringLiteral("@second.user")}
        };
        for (const auto& entry : mentions) {
            const QString& username = entry.first;
            QTextCursor mention = browser->document()->find(entry.second);
            QVERIFY(!mention.isNull());
            mention.setPosition(mention.selectionStart() + 2);
            QVERIFY(mention.charFormat().isAnchor());
            QCOMPARE(mention.charFormat().anchorHref(),
                     QStringLiteral("mattermost-user:///") + username);
        }

        // The sender is already in Storage, so clicking its name must open a
        // profile immediately without waiting for another server lookup.
        QTextCursor senderMention = browser->document()->find(
            QStringLiteral("@Resolved Author"));
        QVERIFY(!senderMention.isNull());
        const int begin = senderMention.selectionStart();
        const auto mentionPoint = [browser, begin] {
            QTextCursor cursor(browser->document());
            cursor.setPosition(begin + 3);
            const QRect characterStart = browser->cursorRect(cursor);
            cursor.setPosition(begin + 4);
            const QRect characterEnd = browser->cursorRect(cursor);
            // The midpoint of two carets is inside the link glyph; compute
            // it afresh after Qt's queued geometry/layout passes.
            return QPoint(
                (characterStart.center().x() + characterEnd.center().x()) / 2,
                characterStart.center().y());
        };
        // setInlineAttachmentContext() just rebuilt the rich-text controls.
        // Their document and viewport geometry can still be pending.
        QTRY_VERIFY_WITH_TIMEOUT(browser->viewport()->isVisible(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(
            browser->viewport()->rect().contains(mentionPoint()), 2000);
        const QString expectedHref =
            QStringLiteral("mattermost-user:///retried.author");
        QTRY_COMPARE_WITH_TIMEOUT(browser->anchorAt(mentionPoint()),
                                  expectedHref, 2000);
        // In the offscreen Qt platform a synthetic mouse click can be
        // consumed by QTextEdit's selection machinery without emitting
        // anchorClicked. Assert the viewport hit-test above, then exercise
        // the actual production link-click signal/slot wiring separately.
        // This catches dropped connections on rebuilt QTextBrowser objects.
        QSignalSpy clickSpy(browser, &QTextBrowser::anchorClicked);
        emit browser->anchorClicked(QUrl(browser->anchorAt(mentionPoint())));
        QCOMPARE(clickSpy.count(), 1);
        QTRY_VERIFY(widget.findChild<UserProfileDialog*>());
    }

    void temporaryProfileHttpFailureRetriesAndResolvesWaiter()
    {
        ProfileServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto& profiles = UserProfileService::instance(backend);
        int callbackCount = 0;
        const BackendUser* resolved = nullptr;
        QSignalSpy arrivals(&profiles, &UserProfileService::profileResolved);

        profiles.ensureUser(kUserId, [&](const BackendUser* user) {
            ++callbackCount;
            resolved = user;
        });

        QTRY_VERIFY_WITH_TIMEOUT(server.requests >= 2, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(callbackCount, 1, 10000);
        QVERIFY(resolved);
        QCOMPARE(resolved->getDisplayName(), QStringLiteral("Resolved Author"));
        QCOMPARE(arrivals.size(), 1);
        QCOMPARE(backend.getStorage().getUserById(kUserId), resolved);
    }
};

QTEST_MAIN(UserProfileRecoveryTest)
#include "UserProfileRecoveryTest.moc"
