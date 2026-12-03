#include <QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/ConversationsManager.h"
#include "backend/events/PostEditedEvent.h"
#include "backend/types/BackendPost.h"
#include "backend/Storage.h"
#include "backend/WebSocketEventHandler.h"
#include "backend/events/PostEvent.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"

using namespace Mattermost;

class WebSocketPostedReplayTest final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void rawEventsRespectResidencyAndSessionLifetime()
    {
        Backend backend;
        ConversationsManager conversations(backend.getStorage());
        PostRepository repository(backend.getStorage(), nullptr, &conversations);
        repository.setBackend(&backend);
        auto& storage = backend.getStorage();
        backend.networkSession().setHost(QStringLiteral("http://127.0.0.1:12345/"));
        storage.addUser({{"id", "user"}, {"username", "tester"}}, true);
        auto* team = storage.addTeam({{"id", "team"}, {"name", "team"}});
        QVERIFY(team);
        auto* channel = storage.addTeamChannel(*team, {
            {"id", "channel"}, {"team_id", "team"}, {"name", "general"},
            {"display_name", "General"}, {"type", "O"}});
        QVERIFY(channel);

        int globalPosts = 0;
        int residentPosts = 0;
        connect(&backend, &Backend::onNewPost, this,
                [&](BackendChannel&, const BackendPost&) { ++globalPosts; });
        connect(channel, &BackendChannel::onNewPost, this,
                [&](BackendPost&) { ++residentPosts; });
        WebSocketEventHandler handler(backend);
        const QJsonObject broadcast {{"channel_id", channel->id}};
        const auto eventData = [](const QJsonObject& post) {
            return QJsonObject {{"post", QString::fromUtf8(
                QJsonDocument(post).toJson(QJsonDocument::Compact))}};
        };
        QJsonObject post {{"id", "cold"}, {"channel_id", channel->id},
                          {"user_id", "other"}, {"message", "cold post"},
                          {"create_at", qint64(1700000000000LL)}};
        handler.handleEvent(PostEvent(eventData(post), broadcast));
        QCOMPARE(globalPosts, 1);
        QCOMPARE(residentPosts, 0);
        QVERIFY(!channel->postIdToPost.contains(QStringLiteral("cold")));
        QCOMPARE(channel->last_root_post_at, uint64_t(1700000000000LL));

        repository.recordChannelOpened(channel->id);
        QVERIFY(repository.shouldRetainChannelInMemory(channel->id));
        post.insert(QStringLiteral("id"), QStringLiteral("resident"));
        post.insert(QStringLiteral("create_at"), qint64(1700000001000LL));
        handler.handleEvent(PostEvent(eventData(post), broadcast));
        auto* resident = channel->postIdToPost.value(QStringLiteral("resident"), nullptr);
        QVERIFY(resident);
        QCOMPARE(globalPosts, 2);
        QCOMPARE(residentPosts, 1);
        handler.handleEvent(PostEvent(eventData(post), broadcast));
        QCOMPARE(globalPosts, 2);
        QCOMPARE(residentPosts, 1);

        post.insert(QStringLiteral("message"), QStringLiteral("edited"));
        post.insert(QStringLiteral("update_at"), qint64(1700000002000LL));
        handler.handleEvent(PostEditedEvent(eventData(post), broadcast));
        QCOMPARE(channel->postIdToPost.value(QStringLiteral("resident"), nullptr), resident);
        QCOMPARE(resident->message, QStringLiteral("edited"));

        repository.detachBackend(backend);
        post.insert(QStringLiteral("message"), QStringLiteral("stale session"));
        handler.handleEvent(PostEditedEvent(eventData(post), broadcast));
        QCOMPARE(resident->message, QStringLiteral("edited"));
    }

    void materializedHistoryDoesNotBecomeNewPostOnReplay()
    {
        Backend backend;
        ConversationsManager conversations(backend.getStorage());
        PostRepository repository(backend.getStorage(), nullptr, &conversations);
        repository.setBackend(&backend);
        Storage& storage = backend.getStorage();
        BackendTeam* team = storage.addTeam(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("team")},
            {QStringLiteral("name"), QStringLiteral("team")}
        });
        QVERIFY(team);
        BackendChannel* channel = storage.addTeamChannel(*team, QJsonObject{
            {QStringLiteral("id"), QStringLiteral("channel")},
            {QStringLiteral("team_id"), QStringLiteral("team")},
            {QStringLiteral("name"), QStringLiteral("general")},
            {QStringLiteral("display_name"), QStringLiteral("General")},
            {QStringLiteral("type"), QStringLiteral("O")}
        });
        QVERIFY(channel);

        // This post was already loaded through an HTTP history request.
        const QJsonObject post{
            {QStringLiteral("id"), QStringLiteral("known-post")},
            {QStringLiteral("channel_id"), QStringLiteral("channel")},
            {QStringLiteral("user_id"), QStringLiteral("other-user")},
            {QStringLiteral("message"), QStringLiteral("old message")},
            {QStringLiteral("create_at"), qint64(1700000000000LL)}
        };
        BackendPost* const existing = channel->addPost(post);
        QVERIFY(existing);

        int backendNotifications = 0;
        int channelNotifications = 0;
        QObject::connect(&backend, &Backend::onNewPost, &backend,
                         [&](BackendChannel&, const BackendPost&) {
            ++backendNotifications;
        });
        QObject::connect(channel, &BackendChannel::onNewPost, &backend,
                         [&](BackendPost&) {
            ++channelNotifications;
        });

        const PostEvent replay(
            QJsonObject{{QStringLiteral("post"),
                         QString::fromUtf8(QJsonDocument(post).toJson(QJsonDocument::Compact))}},
            QJsonObject{{QStringLiteral("channel_id"), QStringLiteral("channel")}});
        WebSocketEventHandler handler(backend);
        handler.handleEvent(replay);
        handler.handleEvent(replay);

        // Neither replay is a new post. In particular, MainWindow's
        // desktop notifications must not be triggered by onNewPost.
        QCOMPARE(channel->postIdToPost.value(QStringLiteral("known-post"), nullptr), existing);
        QCOMPARE(backendNotifications, 0);
        QCOMPARE(channelNotifications, 0);
    }
};

QTEST_GUILESS_MAIN(WebSocketPostedReplayTest)
#include "WebSocketPostedReplayTest.moc"
