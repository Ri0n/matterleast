#include <QtTest>

#include <QDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>

#include "backend/Backend.h"
#include "backend/ChannelTopicPolicy.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendChannelProperties.h"
#include "backend/Storage.h"
#include "chat-area/ChannelTopicEditDialog.h"

using namespace Mattermost;

namespace {
class FakeChannelServer : public QTcpServer
{
public:
    int httpStatus = 200;
    QString returnedHeader;
    QString returnedName = QStringLiteral("Engineering");
    QString returnedPurpose = QStringLiteral("Planning");
    QByteArray requestMethod;
    QByteArray requestPath;
    QJsonObject requestBody;
    int requests = 0;
    QJsonArray rolePermissions;

    FakeChannelServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    if (socket->property("responded").toBool()) return;
                    const QByteArray data = socket->property("received").toByteArray()
                        + socket->readAll();
                    socket->setProperty("received", data);
                    const int headerEnd = data.indexOf("\r\n\r\n");
                    if (headerEnd < 0) return;
                    const QByteArray headers = data.left(headerEnd);
                    int contentLength = 0;
                    for (const QByteArray& line : headers.split('\n')) {
                        if (line.trimmed().toLower().startsWith("content-length:")) {
                            contentLength = line.mid(line.indexOf(':') + 1)
                                                .trimmed().toInt();
                        }
                    }
                    if (data.size() - headerEnd - 4 < contentLength) return;
                    socket->setProperty("responded", true);
                    ++requests;
                    const auto requestLine = headers.split('\n').first().trimmed()
                        .split(' ');
                    requestMethod = requestLine.value(0);
                    requestPath = requestLine.value(1);
                    requestBody = QJsonDocument::fromJson(
                        data.mid(headerEnd + 4, contentLength)).object();

                    const bool allowed = httpStatus == 200;
                    QJsonObject response = allowed
                        ? QJsonObject {
                            {"id", "test-channel"},
                            {"type", "O"},
                            {"header", returnedHeader},
                            {"name", "engineering"},
                            {"display_name", returnedName},
                            {"purpose", returnedPurpose}
                        }
                        : QJsonObject{{"message", "Permission denied"}};
                    if (allowed && requestMethod == "POST" && requestPath.endsWith("/channels")) {
                        response.insert(QStringLiteral("id"), QStringLiteral("created-channel"));
                        response.insert(QStringLiteral("team_id"), requestBody.value(QStringLiteral("team_id")));
                        response.insert(QStringLiteral("type"), requestBody.value(QStringLiteral("type")));
                        response.insert(QStringLiteral("name"), requestBody.value(QStringLiteral("name")));
                    }
                    QJsonDocument responseDocument(response);
                    if (allowed && requestPath.endsWith("/roles/names")) {
                        responseDocument = QJsonDocument(QJsonArray{QJsonObject{
                            {"name", "custom_role"}, {"permissions", rolePermissions}}});
                    } else if (allowed && requestPath.contains("/members/")) {
                        responseDocument = QJsonDocument(QJsonObject{
                            {"user_id", "user"}, {"roles", "custom_role"}});
                    }
                    const QByteArray body = responseDocument.toJson(QJsonDocument::Compact);
                    const QByteArray wire =
                        QByteArrayLiteral("HTTP/1.1 ")
                        + (allowed ? QByteArrayLiteral("200 OK")
                                   : QByteArrayLiteral("403 Forbidden"))
                        + QByteArrayLiteral("\r\nContent-Type: application/json\r\n")
                        + QByteArrayLiteral("Connection: close\r\nContent-Length: ")
                        + QByteArray::number(body.size())
                        + QByteArrayLiteral("\r\n\r\n") + body;
                    socket->write(wire);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

BackendChannel* makeChannel(Backend& backend)
{
    auto& storage = backend.getStorage();
    storage.addUser(QJsonObject {
        {"id", "user"}, {"username", "tester"}
    }, true);
    auto* team = storage.addTeam(QJsonObject {
        {"id", "team"}, {"name", "team"}, {"display_name", "Team"}
    });
    if (!team) return nullptr;
    return storage.addTeamChannel(*team, QJsonObject {
        {"id", "test-channel"}, {"team_id", "team"}, {"name", "engineering"},
        {"type", "O"}, {"display_name", "Engineering"},
        {"purpose", "Planning"}, {"header", "Initial topic"}
    });
}

bool prepare(FakeChannelServer& server)
{
    if (!server.listen(QHostAddress::LocalHost)) return false;
    return true;
}
} // namespace

class ChannelTopicTest final : public QObject
{
    Q_OBJECT
private slots:
    void createChannelWithTopicAndPurpose()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        server.returnedHeader = QStringLiteral("Initial **topic**");
        server.returnedName = QStringLiteral("Channel A");
        server.returnedPurpose = QStringLiteral("Planning");
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* existing = makeChannel(backend);
        QVERIFY(existing && existing->team);
        int failures = 0;
        BackendChannel* created = nullptr;
        backend.createChannel(*existing->team, QStringLiteral("channel-a"),
            server.returnedName, server.returnedPurpose, true,
            [&](BackendChannel& channel) { created = &channel; },
            [&](const QString&) { ++failures; }, server.returnedHeader);
        QTRY_VERIFY(created);
        QCOMPARE(failures, 0);
        QCOMPARE(server.requests, 1);
        QCOMPARE(server.requestMethod, QByteArrayLiteral("POST"));
        QVERIFY(server.requestPath.endsWith(QByteArrayLiteral("/channels")));
        QCOMPARE(server.requestBody.value(QStringLiteral("header")).toString(), server.returnedHeader);
        QCOMPARE(server.requestBody.value(QStringLiteral("purpose")).toString(), server.returnedPurpose);
        QCOMPARE(server.requestBody.value(QStringLiteral("type")).toString(), QStringLiteral("P"));
        QCOMPARE(created->header, server.returnedHeader);
        QCOMPARE(created->purpose, server.returnedPurpose);
        backend.createChannel(*existing->team, QStringLiteral("channel-b"),
            QStringLiteral("Channel B"), QString(), false, {},
            [&](const QString&) { ++failures; }, QString(1025, QLatin1Char('x')));
        QCOMPARE(failures, 1);
        QCOMPARE(server.requests, 1);
    }

    void patchOnlyHeaderAndUpdateCanonicalChannel()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        server.returnedHeader = QStringLiteral("New **Markdown** topic");
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        QSignalSpy changed(channel, &BackendChannel::onUpdated);

        int responses = 0;
        bool ok = false;
        backend.editChannelHeader(*channel, server.returnedHeader,
            [&](bool success, const QString&) {
                ++responses;
                ok = success;
            });
        QTRY_COMPARE(responses, 1);
        QVERIFY(ok);
        QCOMPARE(server.requests, 1);
        QCOMPARE(server.requestMethod, QByteArrayLiteral("PUT"));
        QVERIFY(server.requestPath.endsWith(
            QByteArrayLiteral("/channels/test-channel/patch")));
        QCOMPARE(server.requestBody.size(), 1);
        QCOMPARE(server.requestBody.value(QStringLiteral("header")).toString(),
                 server.returnedHeader);
        QCOMPARE(channel->header, server.returnedHeader);
        QCOMPARE(channel->purpose, QStringLiteral("Planning"));
        QCOMPARE(channel->display_name, QStringLiteral("Engineering"));
        QCOMPARE(changed.count(), 1);
    }

    void propertiesPermissionUsesEffectiveRole()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        int responses = 0;
        bool allowed = false;
        const auto completed = [&](bool result) { allowed = result; ++responses; };

        server.rolePermissions = QJsonArray{QStringLiteral("manage_public_channel_properties")};
        backend.canEditChannelProperties(*channel, completed);
        QTRY_COMPARE(responses, 1);
        QVERIFY(allowed);
        QCOMPARE(server.requests, 3);

        server.rolePermissions = QJsonArray{QStringLiteral("manage_private_channel_properties"),
            QStringLiteral("manage_public_channel_members")};
        backend.canEditChannelProperties(*channel, completed);
        QTRY_COMPARE(responses, 2);
        QVERIFY(!allowed);
        QCOMPARE(server.requests, 6);
    }

    void propertiesPatchPreservesUneditedTopic()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        server.returnedHeader = QStringLiteral("Unrelated server topic");
        server.returnedName = QStringLiteral("Development");
        server.returnedPurpose = QStringLiteral("Implementation");
        Backend backend;
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        bool completed = false;
        bool success = false;
        backend.editChannelProperties(*channel, BackendChannelProperties{
            server.returnedName, channel->header, server.returnedPurpose},
            [&](bool ok, const QString&) { success = ok; completed = true; });
        QTRY_VERIFY(completed);
        QVERIFY(success);
        QCOMPARE(server.requestBody.size(), 2);
        QVERIFY(!server.requestBody.contains(QStringLiteral("header")));
        QCOMPARE(channel->header, QStringLiteral("Initial topic"));
        QCOMPARE(channel->display_name, server.returnedName);
        QCOMPARE(channel->purpose, server.returnedPurpose);
    }

    void forbiddenLeavesLocalStateUnchanged()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        server.httpStatus = 403;
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        QSignalSpy changed(channel, &BackendChannel::onUpdated);
        int responses = 0;
        QString error;
        backend.editChannelHeader(*channel, QStringLiteral("Forbidden change"),
            [&](bool success, const QString& description) {
                QVERIFY(!success);
                ++responses;
                error = description;
            });
        QTRY_COMPARE(responses, 1);
        QCOMPARE(server.requests, 1);
        QVERIFY(error.contains(QStringLiteral("permission"), Qt::CaseInsensitive));
        QCOMPARE(channel->header, QStringLiteral("Initial topic"));
        QCOMPARE(changed.count(), 0);
    }

    void rejectsInvalidLengthWithoutNetwork()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        int responses = 0;
        QString error;
        backend.editChannelHeader(*channel,
            QString(ChannelTopicPolicy::MaximumLength + 1, QLatin1Char('a')),
            [&](bool success, const QString& description) {
                QVERIFY(!success);
                ++responses;
                error = description;
            });
        QCOMPARE(responses, 1);
        QVERIFY(!error.isEmpty());
        QCOMPARE(server.requests, 0);
        QCOMPARE(channel->header, QStringLiteral("Initial topic"));
    }

    void editorValidatesLengthAndKeepsFailedEdits()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        server.httpStatus = 403;
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        ChannelTopicEditDialog dialog(backend, *channel);
        auto* editor = dialog.findChild<QPlainTextEdit*>(
            QStringLiteral("channelTopicEditor"));
        auto* save = dialog.findChild<QPushButton*>(
            QStringLiteral("channelTopicSave"));
        auto* error = dialog.findChild<QLabel*>(
            QStringLiteral("channelTopicError"));
        QVERIFY(editor);
        QVERIFY(save);
        QVERIFY(error);
        QVERIFY(!save->isEnabled());
        editor->setPlainText(
            QString(ChannelTopicPolicy::MaximumLength + 1, QLatin1Char('x')));
        QVERIFY(!save->isEnabled());

        const QString submitted = QStringLiteral("Keep **this** edit");
        editor->setPlainText(submitted);
        QVERIFY(save->isEnabled());
        save->click();
        QTRY_COMPARE(server.requests, 1);
        QTRY_VERIFY(!error->isHidden());
        QVERIFY(error->text().contains(
            QStringLiteral("permission"), Qt::CaseInsensitive));
        QCOMPARE(editor->toPlainText(), submitted);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
        QCOMPARE(channel->header, QStringLiteral("Initial topic"));
    }

    void editorClosesOnSuccessfulPatch()
    {
        FakeChannelServer server;
        QVERIFY(prepare(server));
        server.returnedHeader = QStringLiteral("Updated topic");
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        ChannelTopicEditDialog dialog(backend, *channel);
        auto* editor = dialog.findChild<QPlainTextEdit*>(
            QStringLiteral("channelTopicEditor"));
        auto* save = dialog.findChild<QPushButton*>(
            QStringLiteral("channelTopicSave"));
        QVERIFY(editor);
        QVERIFY(save);
        editor->setPlainText(server.returnedHeader);
        QVERIFY(save->isEnabled());
        save->click();
        QTRY_COMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(channel->header, server.returnedHeader);
    }
};

QTEST_MAIN(ChannelTopicTest)
#include "ChannelTopicTest.moc"
