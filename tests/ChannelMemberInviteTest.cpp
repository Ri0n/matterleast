#include <QtTest>
#include <algorithm>

#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QAction>
#include <QDialog>
#include <QContextMenuEvent>
#include <QEnterEvent>
#include <QComboBox>
#include <QAbstractButton>
#include <QApplication>
#include <QTimer>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QListWidget>
#include "channel-tree-dialogs/DirectoryListWidgets.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

#include "backend/Backend.h"
#include "backend/UserProfileService.h"
#include <memory>
#include "AccountTestSession.h"
#include "backend/WebSocketEventHandler.h"
#include "backend/ServerUiService.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "chat-area/ChatArea.h"
#include "chat-area/outgoing-post/OutgoingPostCreator.h"
#include "chat-area/ChatLogWidget.h"
#include "chat-area/post/PostWidget.h"
#include "post-collection/PostCollectionView.h"
#include "backend/ChannelMemberPagePolicy.h"
#include "backend/ChannelMemberDirectory.h"
#include "backend/PublicChannelDirectory.h"
#include "backend/UserDiscovery.h"
#include "mobile/MobileUserPicker.h"
#include "mobile/MobileDirectoryModel.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "channel-tree-dialogs/ViewChannelMembersListDialog.h"
#include "info-dialogs/UserProfileDialog.h"

using namespace Mattermost;

namespace {
QJsonObject user(const QString& id)
{
    return {{"id", id}, {"username", id}, {"first_name", id},
            {"roles", "system_user custom_system"}};
}

class MemberServer : public QTcpServer
{
public:
    QString grantingRole = QStringLiteral("custom_channel");
    QString permission = QStringLiteral("manage_private_channel_members");
    QStringList extraPermissions;
    bool failRoles = false;
    bool deletedRole = false;
    bool malformedMember = false;
    QString failUser;
    bool rejectChannelCreation = false;
    bool rejectChannelJoin = false;
    QStringList additions;
    QStringList paths;
    QJsonObject search;
    QVector<QJsonObject> searches;
    QSet<QString> existingMembers;
    QJsonArray requestedRoles;
    int count = 1;
    bool roleFixture = false;
    bool displayNameFixture = false;
    QVector<QUrlQuery> memberPageQueries;
    int roleBatchRequests = 0;
    QJsonArray roleBatchIds;
    int postRequests = 0;
    int roleMutations = 0;
    bool denyRoleChange = false;
    QHash<QString, bool> adminOverrides;

    QJsonObject profile(const QString& id) const
    {
        auto result = user(id);
        if (roleFixture && id == QStringLiteral("person02"))
            result.insert(QStringLiteral("roles"), QStringLiteral("system_admin system_user"));
        if (displayNameFixture) {
            if (id == QStringLiteral("person00"))
                result.insert(QStringLiteral("first_name"), QStringLiteral("Zulu"));
            else if (id == QStringLiteral("person01"))
                result.insert(QStringLiteral("first_name"), QStringLiteral("alpha"));
            else if (id == QStringLiteral("person02"))
                result.insert(QStringLiteral("first_name"), QStringLiteral("Charlie"));
            else if (id == QStringLiteral("person03"))
                result.insert(QStringLiteral("first_name"), QStringLiteral("Bravo"));
        }
        return result;
    }

    QJsonObject memberRecord(const QString& userId) const
    {
        const bool admin = adminOverrides.value(userId,
            userId == QStringLiteral("person00")
                || userId == QStringLiteral("person04"));
        const bool guest = userId == QStringLiteral("person01");
        return QJsonObject {
            {QStringLiteral("user_id"), userId},
            {QStringLiteral("channel_id"), QStringLiteral("channel")},
            {QStringLiteral("scheme_admin"), admin},
            {QStringLiteral("roles"), admin
                ? QStringLiteral("channel_admin")
                : guest ? QStringLiteral("channel_guest")
                        : QStringLiteral("channel_user")}
        };
    }

    MemberServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    if (socket->property("answered").toBool()) return;
                    const QByteArray data = socket->property("input").toByteArray() + socket->readAll();
                    socket->setProperty("input", data);
                    const int headerEnd = data.indexOf("\r\n\r\n");
                    if (headerEnd < 0) return;
                    int length = 0;
                    for (const auto& line : data.left(headerEnd).split('\n')) {
                        if (line.toLower().startsWith("content-length:")) {
                            length = line.mid(line.indexOf(':') + 1).trimmed().toInt();
                        }
                    }
                    if (data.size() < headerEnd + 4 + length) return;
                    socket->setProperty("answered", true);
                    const auto request = data.left(data.indexOf('\r')).split(' ');
                    const QUrl url(QString::fromUtf8(request.value(1)));
                    const QString path = url.path();
                    paths.append(path);
                    if (request.value(0) == "POST" && path.endsWith("/posts")) ++postRequests;
                    const auto input = QJsonDocument::fromJson(data.mid(headerEnd + 4, length));
                    int status = 200;
                    QJsonDocument response(QJsonObject {});
                    if (path.endsWith("/roles/names")) {
                        requestedRoles = input.array();
                        QJsonArray roles;
                        for (const auto& name : requestedRoles) {
                            QJsonArray permissions;
                            if (name.toString() == grantingRole) {
                                permissions.append(permission);
                                for (const QString& extra : extraPermissions) {
                                    permissions.append(extra);
                                }
                            }
                            roles.append(QJsonObject {
                                {"name", name}, {"delete_at", deletedRole ? 1 : 0},
                                {"permissions", permissions}
                            });
                        }
                        response = QJsonDocument(roles);
                        if (failRoles) status = 403;
                    } else if (path.endsWith("/members/self")) {
                        response = QJsonDocument(QJsonObject {
                            {"user_id", "self"}, {"channel_id", "channel"},
                            {"team_id", "team"}, {"scheme_admin", true},
                            {"roles", path.contains("/teams/") ? "custom_team" : "custom_channel"}
                        });
                    } else if (path.endsWith("/schemeRoles")
                               && request.value(0) == "PUT") {
                        ++roleMutations;
                        const QString id = path.split(QLatin1Char('/')).value(6);
                        if (denyRoleChange) {
                            status = 403;
                            response = QJsonDocument(QJsonObject {
                                {"message", "Role change permission denied"}});
                        } else {
                            adminOverrides.insert(id,
                                input.object().value("scheme_admin").toBool());
                            response = QJsonDocument(QJsonObject {
                                {"status", "OK"}});
                        }
                    } else if (path.endsWith("/users/search")) {
                        search = input.object();
                        searches.push_back(search);
                        QJsonArray users;
                        for (int index = 0; index < 9; ++index) {
                            const int number = displayNameFixture ? 8 - index : index;
                            const QString id = QStringLiteral("person%1").arg(number, 2, 10, QLatin1Char('0'));
                            if (search.contains("in_channel_id") && !existingMembers.contains(id)) continue;
                            if (search.contains("not_in_channel_id") && existingMembers.contains(id)) continue;
                            users.append(profile(id));
                        }
                        response = QJsonDocument(users);
                    } else if (path.endsWith("/users") && QUrlQuery(url).hasQueryItem(QStringLiteral("in_channel"))) {
                        const QUrlQuery query(url);
                        memberPageQueries.append(query);
                        const int page = query.queryItemValue(QStringLiteral("page")).toInt();
                        const int perPage = query.queryItemValue(QStringLiteral("per_page")).toInt();
                        QJsonArray users;
                        if (roleFixture) {
                            for (int index = page * perPage; index < std::min(count, (page + 1) * perPage); ++index)
                                users.append(profile(QStringLiteral("person%1").arg(index, 2, 10, QLatin1Char('0'))));
                        } else if (page == 0) {
                            users.append(profile(QStringLiteral("self")));
                        }
                        response = QJsonDocument(users);
                    } else if (roleFixture && path.contains("/members/person")
                               && request.value(0) == "GET") {
                        const QString id = path.split(QLatin1Char('/')).last();
                        response = QJsonDocument(memberRecord(id));
                    } else if (path.endsWith("/members/ids")) {
                        ++roleBatchRequests;
                        roleBatchIds = input.array();
                        QJsonArray members;
                        for (const QJsonValue& id : roleBatchIds) {
                            if (roleFixture) {
                                members.append(memberRecord(id.toString()));
                            }
                        }
                        response = QJsonDocument(members);
                    } else if (rejectChannelCreation && request.value(0) == "POST"
                               && (path.endsWith("/channels") || path.endsWith("/channels/group")
                                   || path.endsWith("/channels/direct"))) {
                        status = 403;
                        response = QJsonDocument(QJsonObject{{"message", "Channel creation denied"}});
                    } else if (rejectChannelJoin && path.endsWith("/members") && request.value(0) == "POST") {
                        status = 403;
                        response = QJsonDocument(QJsonObject{{"message", "Join denied"}});
                    } else if (path.endsWith("/members") && request.value(0) == "POST") {
                        const QString id = input.object().value("user_id").toString();
                        additions.append(id);
                        if (id == failUser) {
                            status = 403;
                            response = QJsonDocument(QJsonObject {{"message", "Permission denied for this person"}});
                        } else {
                            ++count;
                            existingMembers.insert(id);
                            response = QJsonDocument(QJsonObject {
                                {"user_id", id}, {"channel_id", malformedMember ? "wrong" : "channel"},
                                {"roles", "channel_user"}
                            });
                        }
                    } else if (path.endsWith("/stats")) {
                        response = QJsonDocument(QJsonObject {{"member_count", count}});
                    } else if (path.endsWith("/members")) {
                        if (roleFixture) {
                            response = QJsonDocument(QJsonArray {
                                memberRecord(QStringLiteral("person03")),
                                memberRecord(QStringLiteral("person01")),
                                memberRecord(QStringLiteral("person00")),
                                memberRecord(QStringLiteral("person02"))
                            });
                        } else {
                            response = QJsonDocument(QJsonArray {
                                QJsonObject {{QStringLiteral("user_id"),
                                              QStringLiteral("self")}}
                            });
                        }
                    } else if (path.endsWith("/users/ids")) {
                        QJsonArray users;
                        for (const auto& id : input.array()) {
                            users.append(profile(id.toString()));
                        }
                        response = QJsonDocument(users);
                    } else if (path.contains("/status/ids")) {
                        response = QJsonDocument(QJsonArray {});
                    }
                    const auto body = response.toJson(QJsonDocument::Compact);
                    socket->write("HTTP/1.1 " + QByteArray::number(status)
                        + (status == 200 ? " OK\r\n" : " Forbidden\r\n")
                        + "Content-Type: application/json\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    bool start()
    {
        if (!listen(QHostAddress::LocalHost)) return false;
        return true;
    }
    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1/").arg(serverPort());
    }
};

BackendChannel* makeChannel(Backend& backend, const QString& type = QStringLiteral("P"))
{
    auto& storage = backend.getStorage();
    storage.addUser(user(QStringLiteral("self")), true);
    auto* team = storage.addTeam(QJsonObject {{"id", "team"}, {"name", "team"}});
    return storage.addTeamChannel(*team, QJsonObject {
        {"id", "channel"}, {"team_id", "team"}, {"name", "test"},
        {"display_name", "Test Channel"}, {"type", type}
    });
}
} // namespace

class ChannelMemberInviteTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void postingPermission_data()
    {
        QTest::addColumn<bool>("isPublic");
        QTest::addColumn<QString>("role");
        QTest::addColumn<QString>("right");
        QTest::addColumn<bool>("fail");
        QTest::addColumn<int>("expected");
        using P = Backend::PostingPermission;
        QTest::newRow("channel") << false << "custom_channel" << "create_post" << false << int(P::Allowed);
        QTest::newRow("public") << true << "custom_team" << "create_post_public" << false << int(P::Allowed);
        QTest::newRow("private") << false << "custom_team" << "create_post_public" << false << int(P::Denied);
        QTest::newRow("scope") << true << "custom_channel" << "create_post_public" << false << int(P::Denied);
        QTest::newRow("lookup-failed") << true << "custom_team" << "create_post" << true << int(P::Unknown);
    }

    void postingPermission()
    {
        QFETCH(bool, isPublic);
        QFETCH(QString, role);
        QFETCH(QString, right);
        QFETCH(bool, fail);
        QFETCH(int, expected);
        MemberServer server;
        QVERIFY(server.start());
        server.grantingRole = role;
        server.permission = right;
        server.failRoles = fail;
        Backend backend;
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend, isPublic ? QStringLiteral("O") : QStringLiteral("P"));
        QVERIFY(channel);
        int result = -1;
        backend.checkPostingPermission(*channel, [&](Backend::PostingPermission value) { result = int(value); });
        QTRY_COMPARE(result, expected);
    }

    void readOnlyComposerKeepsDraft()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        ChatArea area(&account, *channel, QString(), false);
        auto* composer = area.findChild<OutgoingPostCreator*>();
        QVERIFY(composer);
        area.show();
        composer->setPlainText(QStringLiteral("Draft A"));
        composer->sendPostButtonAction();
        QCOMPARE(composer->toPlainText(), QStringLiteral("Draft A"));
        QTRY_VERIFY(composer->isReadOnly());
        auto* panel = area.findChild<QWidget*>(QStringLiteral("composerPanel"));
        QVERIFY(panel && panel->isHidden());
        QVERIFY(!composer->isVisible());
        QVERIFY(area.findChild<ChatLogWidget*>()->isVisible());
        QVERIFY(server.requestedRoles.contains("custom_channel"));
        composer->sendPostButtonAction();
        QCOMPARE(composer->toPlainText(), QStringLiteral("Draft A"));
        QCOMPARE(server.postRequests, 0);
    }

    void shortRandomMemberPageCannotRedefineLargeCount()
    {
        constexpr int memberCount = 9237;
        constexpr int pageSize = 50;

        const auto randomShort = Mattermost::channelMemberPageDecision(
            memberCount, 100, pageSize, 0);
        QVERIFY(!randomShort.acceptPage);
        QCOMPARE(randomShort.availableCount, 0);

        const auto randomFull = Mattermost::channelMemberPageDecision(
            memberCount, 100, pageSize, pageSize);
        QVERIFY(randomFull.acceptPage);
        QCOMPARE(randomFull.availableCount, pageSize);

        const auto tail = Mattermost::channelMemberPageDecision(
            memberCount, 9200, pageSize, 37);
        QVERIFY(tail.acceptPage);
        QCOMPARE(tail.availableCount, 37);

        const auto shortTail = Mattermost::channelMemberPageDecision(
            memberCount, 9200, pageSize, 36);
        QVERIFY(!shortTail.acceptPage);
        QCOMPARE(shortTail.availableCount, 0);
    }

    void effectivePermission_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("role");
        QTest::addColumn<QString>("permission");
        QTest::addColumn<bool>("allowed");
        QTest::newRow("private-channel-role") << "P" << "custom_channel" << "manage_private_channel_members" << true;
        QTest::newRow("public-channel-role") << "O" << "custom_channel" << "manage_public_channel_members" << true;
        QTest::newRow("team-role") << "P" << "custom_team" << "manage_private_channel_members" << true;
        QTest::newRow("system-role") << "P" << "custom_system" << "manage_private_channel_members" << true;
        QTest::newRow("admin-flag-does-not-grant") << "P" << "unassigned_role" << "manage_private_channel_members" << false;
        QTest::newRow("public-permission-is-not-private") << "P" << "custom_channel" << "manage_public_channel_members" << false;
        QTest::newRow("direct") << "D" << "custom_system" << "manage_private_channel_members" << false;
        QTest::newRow("group") << "G" << "custom_system" << "manage_private_channel_members" << false;
    }
    void effectivePermission()
    {
        QFETCH(QString, type);
        QFETCH(QString, role);
        QFETCH(QString, permission);
        QFETCH(bool, allowed);
        MemberServer server;
        QVERIFY(server.start());
        server.grantingRole = role;
        server.permission = permission;
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        channel->type = type == "D" ? BackendChannel::directChannel
            : type == "G" ? BackendChannel::groupChannel
            : type == "O" ? BackendChannel::publicChannel : BackendChannel::privateChannel;
        bool done = false;
        bool result = !allowed;
        backend.canAddChannelMembers(*channel, [&](bool value) { result = value; done = true; });
        QTRY_VERIFY(done);
        QCOMPARE(result, allowed);
        if (type == "P" || type == "O") {
            QVERIFY(server.requestedRoles.contains("custom_system"));
            QVERIFY(server.requestedRoles.contains("custom_team"));
            QVERIFY(server.requestedRoles.contains("custom_channel"));
        } else {
            QVERIFY(server.paths.isEmpty());
        }
    }

    void permissionFailuresAndArchivedChannelsHideTheAction_data()
    {
        QTest::addColumn<int>("failure");
        QTest::newRow("role-request-denied") << 0;
        QTest::newRow("deleted-role") << 1;
        QTest::newRow("archived") << 2;
    }
    void permissionFailuresAndArchivedChannelsHideTheAction()
    {
        QFETCH(int, failure);
        MemberServer server;
        QVERIFY(server.start());
        server.failRoles = failure == 0;
        server.deletedRole = failure == 1;
        SingleAccountTestSession fixture(QStringLiteral("member-dialog"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        if (failure == 2) channel->delete_at = 1;
        bool done = false;
        backend.canAddChannelMembers(*channel, [&](bool allowed) { QVERIFY(!allowed); done = true; });
        QTRY_VERIFY(done);
        ViewChannelMembersListDialog dialog(account, backend, *channel, nullptr);
        auto* add = dialog.findChild<QPushButton*>("addChannelMembersButton");
        QVERIFY(add);
        QTest::qWait(100);
        QVERIFY(add->isHidden());
    }

    void memberDialogOffersSharedPickerWhenAllowed()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("member-dialog"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        ViewChannelMembersListDialog dialog(account, backend, *channel, nullptr);
        auto* add = dialog.findChild<QPushButton*>("addChannelMembersButton");
        QVERIFY(add);
        QTRY_VERIFY(!add->isHidden());
        add->click();
        auto* picker = dynamic_cast<UserSearchDialog*>(dialog.findChild<QDialog*>());
        QVERIFY(picker);
        QVERIFY(!add->isEnabled());
        QVERIFY(picker->findChild<QWidget*>("conversationParticipants"));
        QVERIFY(picker->findChild<QPushButton*>("addSelectedMembersButton"));
        QVERIFY(!picker->findChild<QPushButton*>("newConversationButton"));
        picker->reject();
    }

    void memberDirectoryRetainsPagedRowsAndRoleStateWithoutDialog()
    {
        MemberServer server;
        server.roleFixture = true;
        server.displayNameFixture = true;
        server.existingMembers = {QStringLiteral("person00"), QStringLiteral("person01"),
                                  QStringLiteral("person02"), QStringLiteral("person03")};
        server.count = 4;
        server.extraPermissions.append(QStringLiteral("manage_channel_roles"));
        QVERIFY(server.start());
        Backend backend;
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        ChannelMemberDirectory directory(backend, *channel);
        QSignalSpy completed(&directory, &ChannelMemberDirectory::rangeFinished);
        directory.start();
        QTRY_COMPARE(directory.itemCount(), 4);
        directory.requestRange(0, 2);
        directory.requestRange(1, 3);
        QTRY_COMPARE(completed.size(), 2);
        QTRY_VERIFY(directory.rolePermissionReady());
        const QStringList expected{QStringLiteral("person01"), QStringLiteral("person03"),
                                   QStringLiteral("person02"), QStringLiteral("person00")};
        for (int i = 0; i < expected.size(); ++i)
            QCOMPARE(directory.userIdAt(i), expected.at(i));
        QCOMPARE(server.memberPageQueries.size(), 1);
        QCOMPARE(server.memberPageQueries.first().queryItemValue(QStringLiteral("in_channel")), channel->id);
        QCOMPARE(server.memberPageQueries.first().queryItemValue(QStringLiteral("per_page")), QStringLiteral("50"));
        QVERIFY(!server.memberPageQueries.first().hasQueryItem(QStringLiteral("sort")));
        QVERIFY(directory.userAt(0));
        QVERIFY(directory.roleState(QStringLiteral("person00")).admin);
        QVERIFY(!directory.roleState(QStringLiteral("person01")).editable);
        QVERIFY(directory.roleState(QStringLiteral("person03")).editable);
        directory.setMemberRole(QStringLiteral("person03"), true);
        QVERIFY(directory.roleState(QStringLiteral("person03")).pending);
        QTRY_VERIFY(!directory.roleState(QStringLiteral("person03")).pending);
        QVERIFY(directory.roleState(QStringLiteral("person03")).admin);
        directory.setSearchText(QStringLiteral("person03"));
        QCOMPARE(directory.itemCount(), 1);
        QSignalSpy resets(&directory, &ChannelMemberDirectory::resetting);
        directory.setSearchText(QStringLiteral("person"));
        QCOMPARE(directory.itemCount(), expected.size());
        for (int i = 0; i < expected.size(); ++i)
            QCOMPARE(directory.userIdAt(i), expected.at(i));
        // The remote fixture deliberately returns a different order; wait for
        // it to replace the immediate cached projection.
        QTRY_COMPARE(resets.size(), 2);
        QCOMPARE(directory.itemCount(), expected.size());
        for (int i = 0; i < expected.size(); ++i)
            QCOMPARE(directory.userIdAt(i), expected.at(i));
        QCOMPARE(server.search.value(QStringLiteral("in_channel_id")).toString(), channel->id);
        directory.setSearchText({});
        QCOMPARE(directory.itemCount(), 4);
        QCOMPARE(directory.userIdAt(0), expected.first());

        // A multi-page channel must preserve global server username order,
        // even when the first page's display names are deliberately inverted.
        server.count = 60;
        channel->member_count = 60;
        emit channel->onUserAdded(*backend.getStorage().getUserById(QStringLiteral("person00")));
        QCOMPARE(directory.itemCount(), 60);
        completed.clear();
        directory.requestRange(0, 59);
        QTRY_COMPARE(completed.size(), 1);
        for (int i = 0; i < 60; ++i)
            QCOMPARE(directory.userIdAt(i), QStringLiteral("person%1").arg(i, 2, 10, QLatin1Char('0')));
        QCOMPARE(server.memberPageQueries.size(), 3);
        emit backend.sessionEnding();
        QVERIFY(!directory.active());
        QVERIFY(!directory.userAt(0));
    }

    void channelMemberListDisplaysMembershipRoles()
    {
        MemberServer server;
        server.roleFixture = true;
        server.count = 4;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("member-dialog"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);

        ViewChannelMembersListDialog dialog(account, backend, *channel, nullptr);
        dialog.resize(800, 520);
        dialog.show();

        QVERIFY(!dialog.findChild<QLabel*>(QStringLiteral("memberRoleHeader")));

        const auto labels = [&dialog] {
            QStringList result;
            const auto roles = dialog.findChildren<QAbstractButton*>(
                QStringLiteral("memberRole"));
            for (const auto* label : roles) {
                result.append(label->text());
            }
            result.sort();
            return result;
        };
        const QStringList expected {
            QStringLiteral("Channel admin"), QStringLiteral("Guest"),
            QStringLiteral("Member"), QStringLiteral("System admin")
        };
        QTRY_COMPARE(labels(), expected);
        QTRY_VERIFY(dialog.property("channelRolePermissionReady").toBool());
        for (auto* role : dialog.findChildren<QAbstractButton*>(QStringLiteral("memberRole")))
            QVERIFY(!role->isEnabled());
        QCOMPARE(server.roleBatchRequests, 1); // One batch for the ordered user page.
        const auto admin = channel->members.constFind(QStringLiteral("person00"));
        QVERIFY(admin != channel->members.cend());
        QVERIFY(admin.value().isAdmin);
        const auto guest = channel->members.constFind(QStringLiteral("person01"));
        QVERIFY(guest != channel->members.cend());
        QCOMPARE(guest.value().roles, QStringLiteral("channel_guest"));
        // Custom status remains part of the member row.
        QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("memberCustomStatus")));
    }

    void searchLoadsUncachedChannelRolesInOneBatch()
    {
        MemberServer server;
        server.roleFixture = true;
        server.existingMembers.insert(QStringLiteral("person04"));
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("member-dialog"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);

        ViewChannelMembersListDialog dialog(account, backend, *channel, nullptr);
        dialog.resize(800, 520);
        dialog.show();
        QVERIFY(!channel->members.contains(QStringLiteral("person04")));
        QTRY_COMPARE(server.roleBatchRequests, 1);

        auto* filter = dialog.findChild<QLineEdit*>(
            QStringLiteral("filterLineEdit"));
        QVERIFY(filter);
        filter->setFocus();
        QTest::keyClicks(filter, "person04");

        QTRY_COMPARE(server.roleBatchRequests, 2);
        QCOMPARE(server.roleBatchIds,
                 QJsonArray {QStringLiteral("person04")});
        QTRY_VERIFY(dialog.findChild<QAbstractButton*>(
            QStringLiteral("memberRole")));
        QTRY_COMPARE(dialog.findChild<QAbstractButton*>(
                         QStringLiteral("memberRole"))->text(),
                     QStringLiteral("Channel admin"));
        QVERIFY(channel->members.contains(QStringLiteral("person04")));
    }

    void channelRolePermissionRequiresBothRights_data()
    {
        QTest::addColumn<QString>("permissions");
        QTest::addColumn<bool>("allowed");
        QTest::newRow("both") << "manage_private_channel_members manage_channel_roles" << true;
        QTest::newRow("members-only") << "manage_private_channel_members" << false;
        QTest::newRow("roles-only") << "manage_channel_roles" << false;
        QTest::newRow("neither") << "read_channel" << false;
    }

    void channelRolePermissionRequiresBothRights()
    {
        QFETCH(QString, permissions);
        QFETCH(bool, allowed);
        MemberServer server;
        const QStringList granted = permissions.split(QLatin1Char(' '));
        server.permission = granted.first();
        server.extraPermissions = granted.mid(1);
        QVERIFY(server.start());
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        bool resolved = false;
        bool canEdit = !allowed;
        backend.canManageChannelRoles(*channel, [&](bool permitted) {
            canEdit = permitted;
            resolved = true;
        });
        QTRY_VERIFY(resolved);
        QCOMPARE(canEdit, allowed);
    }

    void channelMemberInlineActionsChangeAdminRole()
    {
        MemberServer server;
        server.roleFixture = true;
        server.count = 4;
        server.extraPermissions.append(QStringLiteral("manage_channel_roles"));
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("member-dialog"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);

        ViewChannelMembersListDialog dialog(account, backend, *channel, nullptr);
        dialog.resize(800, 520);
        dialog.show();
        QTRY_VERIFY(dialog.property("channelRolePermissionReady").toBool());

        const auto rowFor = [&dialog](const QString& id) -> QWidget* {
            for (QWidget* row : dialog.findChildren<QWidget*>(
                     QStringLiteral("channelMemberRow"))) {
                if (row->property("memberUserId").toString() == id) {
                    return row;
                }
            }
            return nullptr;
        };
        const auto roleFor = [&dialog](const QString& id) -> QString {
            for (QAbstractButton* role : dialog.findChildren<QAbstractButton*>(
                     QStringLiteral("memberRole"))) {
                if (role->parentWidget()
                    && role->parentWidget()->property(
                           "memberUserId").toString() == id) {
                    return role->text();
                }
            }
            return {};
        };
        QTRY_VERIFY(rowFor(QStringLiteral("person03")));
        QCOMPARE(roleFor(QStringLiteral("person03")), QStringLiteral("Member"));
        const auto roleButtonFor = [&rowFor](const QString& id) -> QAbstractButton* {
            QWidget* row = rowFor(id);
            return row ? row->findChild<QAbstractButton*>(QStringLiteral("memberRole")) : nullptr;
        };
        QTRY_VERIFY(roleButtonFor(QStringLiteral("person03")) && roleButtonFor(QStringLiteral("person03"))->isEnabled());
        QTRY_VERIFY(roleButtonFor(QStringLiteral("person01")));
        QVERIFY(!roleButtonFor(QStringLiteral("person01"))->isEnabled());
        QTRY_VERIFY(roleButtonFor(QStringLiteral("person02")));
        QVERIFY(!roleButtonFor(QStringLiteral("person02"))->isEnabled());

        auto* row = rowFor(QStringLiteral("person03"));
        auto* avatar = row->findChild<QToolButton*>(QStringLiteral("memberAvatar"));
        QVERIFY(avatar);
        QVERIFY(row->findChild<QAbstractButton*>(QStringLiteral("removeChannelMember")));
        QTest::mouseClick(avatar, Qt::LeftButton);
        QTRY_VERIFY(dialog.findChild<UserProfileDialog*>());
        dialog.findChild<UserProfileDialog*>()->close();
        QVERIFY(!rowFor(QStringLiteral("person01"))->findChild<QAbstractButton*>(QStringLiteral("memberChannelRole"))->isVisible());
        QVERIFY(rowFor(QStringLiteral("person02"))->findChild<QAbstractButton*>(QStringLiteral("memberChannelRole"))->isVisible());

        QTest::keyClick(roleButtonFor(QStringLiteral("person03")), Qt::Key_Space);
        QTRY_VERIFY(qobject_cast<QMenu*>(QApplication::activePopupWidget()));
        auto* roleMenu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        auto* adminAction = roleMenu->findChild<QAction*>(QStringLiteral("selectChannelAdmin"));
        QVERIFY(adminAction);
        adminAction->trigger();
        roleMenu->close();
        QTRY_COMPARE(server.roleMutations, 1);
        QTRY_COMPARE(roleFor(QStringLiteral("person03")),
                     QStringLiteral("Channel admin"));
        QVERIFY(channel->members.constFind(QStringLiteral("person03")).value().isAdmin);
        QTRY_VERIFY(roleButtonFor(QStringLiteral("person03"))->isEnabled());

        QTest::keyClick(roleButtonFor(QStringLiteral("person03")), Qt::Key_Space);
        QTRY_VERIFY(qobject_cast<QMenu*>(QApplication::activePopupWidget()));
        roleMenu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        auto* memberAction = roleMenu->findChild<QAction*>(QStringLiteral("selectChannelMember"));
        QVERIFY(memberAction);
        memberAction->trigger();
        roleMenu->close();
        QTRY_COMPARE(server.roleMutations, 2);
        QTRY_COMPARE(roleFor(QStringLiteral("person03")), QStringLiteral("Member"));
        QVERIFY(!channel->members.constFind(QStringLiteral("person03")).value().isAdmin);
        QTRY_VERIFY(roleButtonFor(QStringLiteral("person03"))->isEnabled());

        // Server rejection must not update the locally displayed role.
        server.denyRoleChange = true;
        bool finished = false;
        bool succeeded = true;
        backend.setChannelMemberAdmin(*channel, QStringLiteral("person03"), true,
            [&](bool result, const QString&) {
                succeeded = result;
                finished = true;
            });
        QTRY_VERIFY(finished);
        QVERIFY(!succeeded);
        QCOMPARE(roleFor(QStringLiteral("person03")), QStringLiteral("Member"));
        QCOMPARE(server.roleMutations, 3);
    }

    void transliteratedMemberSearchKeepsScopeAndDeduplicatesById()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.existingMembers.insert(QStringLiteral("person03"));
        Backend backend;
        backend.networkSession().setHost(server.baseUrl());
        makeChannel(backend);
        UserSearchOptions options;
        options.term = QStringLiteral("Тест");
        options.teamId = QStringLiteral("team");
        options.notInChannelId = QStringLiteral("channel");
        int completed = 0;
        ChannelMembershipSearchResult result;
        UserProfileService::instance(backend).searchChannelMembershipCandidates(options,
            [&](ChannelMembershipSearchResult value) {
                result = std::move(value);
                ++completed;
            });
        QTRY_COMPARE(completed, 1);
        QCOMPARE(server.searches.size(), 4);
        QSet<QString> queries;
        for (const auto& request : server.searches) {
            QCOMPARE(request.value("team_id").toString(), QStringLiteral("team"));
            const bool member = request.value("in_channel_id").toString() == "channel";
            QCOMPARE(request.value("not_in_channel_id").toString() == "channel", !member);
            queries.insert(request.value("term").toString() + (member ? "+" : "-"));
        }
        const QSet<QString> expected{"Тест+", "Тест-", "test+", "test-"};
        QCOMPARE(queries, expected);
        QCOMPARE(result.users.size(), 9);
        QCOMPARE(result.memberIds, QSet<QString>{"person03"});
    }

    void sharedMembershipSearchAndBatchCanRunWithoutPicker()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.existingMembers.insert(QStringLiteral("person03"));
        Backend backend;
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        UserSearchOptions options;
        options.term = QStringLiteral("person");
        options.teamId = QStringLiteral("team");
        options.notInChannelId = QStringLiteral("channel");
        bool searched = false;
        ChannelMembershipSearchResult result;
        UserProfileService::instance(backend).searchChannelMembershipCandidates(options,
            [&](ChannelMembershipSearchResult value) {
                result = std::move(value);
                searched = true;
            });
        QTRY_VERIFY(searched);
        QCOMPARE(result.users.size(), 9);
        QCOMPARE(result.memberIds.size(), 1);
        QVERIFY(result.memberIds.contains(QStringLiteral("person03")));

        auto receiver = std::make_unique<QObject>();
        QStringList added;
        bool completed = false;
        backend.addChannelMembers(*channel, {"person00", "person01"}, *receiver,
            [&](const QString& id) {
                added.append(id);
                receiver.reset();
            }, [&](bool, const QString&) { completed = true; });
        QTRY_COMPARE(added.size(), 1);
        QCOMPARE(added.first(), QStringLiteral("person00"));
        QCOMPARE(server.additions, QStringList{QStringLiteral("person00")});
        QVERIFY(channel->members.contains(QStringLiteral("person00")));
        QVERIFY(!completed);
    }

    void quickPickerPreservesUnsentChipsAndRechecksPermission()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.failUser = QStringLiteral("person01");
        server.existingMembers.insert(QStringLiteral("person03"));
        SingleAccountTestSession fixture(QStringLiteral("quick-member-picker"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        MobileUserPicker picker;
        picker.open(account, channel);
        QVERIFY(picker.active());
        picker.search(QStringLiteral("person"));
        QTRY_COMPARE(picker.rows().size(), 9);
        auto* profile = backend.getStorage().getUserById(QStringLiteral("person00"));
        QVERIFY(profile);
        const auto rowForUser = [&picker] {
            for (const auto& value : picker.rows()) {
                const auto row = value.toMap();
                if (row.value("id").toString() == QStringLiteral("person00")) return row;
            }
            return QVariantMap{};
        };
        profile->status = QStringLiteral("away");
        emit profile->onStatusChanged();
        profile->props.customStatus.text = QStringLiteral("Synthetic status");
        profile->props.customStatus.expiresAt = QStringLiteral("0001-01-01T00:00:00Z");
        emit profile->onCustomStatusChanged();
        QTRY_COMPARE(rowForUser().value("presence").toString(), QStringLiteral("away"));
        QTRY_COMPARE(rowForUser().value("statusText").toString(), QStringLiteral("Synthetic status"));
        picker.toggle(QStringLiteral("person03"));
        QCOMPARE(picker.selected().size(), 0);
        picker.toggle(QStringLiteral("person00"));
        picker.toggle(QStringLiteral("person01"));
        QCOMPARE(picker.selected().size(), 2);
        picker.submit();
        QTRY_VERIFY(!picker.busy());
        QCOMPARE(server.additions, (QStringList{"person00", "person01"}));
        QCOMPARE(picker.selected().size(), 1);
        QCOMPARE(picker.selected().first().toMap().value("id").toString(), QStringLiteral("person01"));
        QVERIFY(picker.status().contains(QStringLiteral("Permission denied")));
        server.failUser.clear();
        picker.submit();
        QTRY_VERIFY(!picker.busy());
        QCOMPARE(picker.selected().size(), 0);
        QCOMPARE(server.additions, (QStringList{"person00", "person01", "person01"}));
        picker.clear();
        QVERIFY(!picker.active());
    }

    void quickDirectoryDoesNotRetryRejectedJoinOrCreation()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.rejectChannelCreation = true;
        server.rejectChannelJoin = true;
        SingleAccountTestSession fixture(QStringLiteral("quick-channel-directory"));
        auto& [manager, account, session, backend] = fixture;
        backend.networkSession().setHost(server.baseUrl());
        auto* existing = makeChannel(backend, QStringLiteral("O"));
        auto* team = existing->team;
        QVERIFY(team);
        BackendChannel notJoined(backend.getStorage(), QJsonObject{
            {"id", "unjoined"}, {"team_id", "team"}, {"name", "other"}, {"type", "O"}});
        PublicChannelDirectory source(backend, *team);
        bool completed = false;
        QString opened;
        source.openChannel(notJoined, [&](const QString& id) {
            opened = id; completed = true;
        });
        QTRY_VERIFY(completed);
        QVERIFY(opened.isEmpty());
        QVERIFY(!backend.getStorage().getChannelById(QStringLiteral("unjoined")));
        MobileDirectoryModel model;
        model.openCreation(account, *team);
        QCOMPARE(model.mode(), int(MobileDirectoryModel::Creation));
        QSignalSpy selected(&model, &MobileDirectoryModel::channelSelected);
        model.createChannel(QStringLiteral("New channel"), QStringLiteral("new-channel"), {}, {}, false);
        QTRY_VERIFY(!model.mutating());
        QVERIFY(model.status().contains(QStringLiteral("Channel creation denied")));
        QCOMPARE(selected.size(), 0);
        model.clear();
        QCOMPARE(model.mode(), int(MobileDirectoryModel::None));
        QCOMPARE(model.rowCount(), 0);
    }

    void existingMembersOutsideTheCacheRemainVisibleAndCannotBeAdded()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.existingMembers.insert(QStringLiteral("person03"));
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel->members.isEmpty());
        QPointer<UserSearchDialog> picker = UserSearchDialog::showChannelMemberPicker(backend, *channel);
        auto* edit = picker->findChild<QLineEdit*>("filterLineEdit");
        auto* table = picker->findChild<QListWidget*>("listWidget");
        auto* add = picker->findChild<QPushButton*>("addSelectedMembersButton");
        QTest::keyClicks(edit, "person");
        QTRY_COMPARE(table->count(), 9);
        QCOMPARE(table->item(3)->text(), QStringLiteral("person03"));
        QCOMPARE(table->item(3)->data(DirectoryMetaRole).toString(), QStringLiteral("Already in channel"));
        table->setCurrentRow(3);
        emit table->itemActivated(table->item(3));
        QVERIFY(!add->isEnabled());
        picker->accept();
        QVERIFY(server.additions.isEmpty());
        QVERIFY(picker);
        table->setCurrentRow(4);
        QVERIFY(add->isEnabled());
        QCOMPARE(table->item(4)->data(DirectoryMetaRole).toString(), QStringLiteral("Not in channel"));
        picker->reject();
    }

    void multipleAdditionsRetainFailuresAndRetryOnlyRemainingPeople()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.failUser = QStringLiteral("person03");
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QPointer<UserSearchDialog> picker = UserSearchDialog::showChannelMemberPicker(backend, *channel);
        QSignalSpy accepted(picker, &QDialog::accepted);
        auto* edit = picker->findChild<QLineEdit*>("filterLineEdit");
        auto* table = picker->findChild<QListWidget*>("listWidget");
        auto* add = picker->findChild<QPushButton*>("addSelectedMembersButton");
        QTest::keyClicks(edit, "person");
        QTRY_COMPARE(table->count(), 9);
        QCOMPARE(server.search.value("team_id").toString(), QStringLiteral("team"));
        QCOMPARE(server.searches.size(), 2);
        bool searchedMembers = false;
        bool searchedNonMembers = false;
        for (const auto& search : server.searches) {
            searchedMembers |= search.value("in_channel_id").toString() == "channel";
            searchedNonMembers |= search.value("not_in_channel_id").toString() == "channel";
        }
        QVERIFY(searchedMembers);
        QVERIFY(searchedNonMembers);
        for (int row = 0; row < 9; ++row) {
            table->setCurrentRow(row);
            emit table->itemActivated(table->item(row));
        }
        QVERIFY(add->isEnabled()); // Channels do not inherit the GM size limit.
        add->click();
        auto* error = picker->findChild<QLabel*>("channelMemberError");
        QTRY_VERIFY(!error->isHidden());
        QVERIFY(error->text().contains("Permission denied"));
        QCOMPARE(accepted.size(), 0);
        QCOMPARE(channel->members.size(), 3);
        QCOMPARE(server.additions.size(), 4);
        QCOMPARE(table->count(), 9);
        for (int row = 0; row < 9; ++row) {
            QCOMPARE(table->item(row)->data(DirectoryMetaRole).toString(), row < 3
                ? QStringLiteral("Already in channel") : QStringLiteral("Not in channel"));
            QCOMPARE(bool(table->item(row)->flags() & Qt::ItemIsSelectable), row >= 3);
        }
        server.failUser.clear();
        add->click();
        QTRY_COMPARE(accepted.size(), 1);
        QCOMPARE(channel->members.size(), 9);
        QCOMPARE(server.additions.size(), 10);
        QCOMPARE(server.additions.count("person00"), 1);
        QCOMPARE(server.additions.count("person03"), 2);
        QVERIFY(!server.paths.contains("/api/v4/channels/group"));
        QVERIFY(!server.paths.contains("/api/v4/channels/direct"));
    }

    void conversationPickerKeepsItsOwnActionsAndSizeLimit()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("conversation-picker"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        makeChannel(backend);
        QPointer<UserSearchDialog> picker = UserSearchDialog::showConversationPicker(account);
        QVERIFY(picker);
        auto* edit = picker->findChild<QLineEdit*>("filterLineEdit");
        auto* table = picker->findChild<QListWidget*>("listWidget");
        auto* create = picker->findChild<QPushButton*>("newConversationButton");
        QVERIFY(create);
        QVERIFY(!picker->findChild<QPushButton*>("addSelectedMembersButton"));
        QTest::keyClicks(edit, "person");
        QTRY_COMPARE(table->count(), 9);
        for (int row = 0; row < 8; ++row) {
            table->setCurrentRow(row);
            emit table->itemActivated(table->item(row));
        }
        QVERIFY(!create->isEnabled());
        QVERIFY(!create->toolTip().isEmpty());
        QVERIFY(server.additions.isEmpty());
        picker->reject();
    }

    void inlineCustomStatusUpdatesAndEscapesUserText()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("member-dialog"));
        auto& [manager, account, session, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        ViewChannelMembersListDialog dialog(account, backend, *channel, nullptr);
        dialog.show();
        QTRY_VERIFY(dialog.findChild<QLabel*>("memberCustomStatus"));
        auto* label = dialog.findChild<QLabel*>("memberCustomStatus");
        auto profile = user(QStringLiteral("self"));
        const auto setStatus = [&](const QJsonObject& status) {
            profile.insert("props", QJsonObject {{"customStatus",
                QString::fromUtf8(QJsonDocument(status).toJson(QJsonDocument::Compact))}});
            backend.getStorage().addUser(profile);
        };
        setStatus(QJsonObject {{"emoji", "coffee"}, {"text", "<focus>"}});
        QVERIFY(label->text().contains("&lt;focus&gt;"));
        QVERIFY(!label->text().contains(":coffee:"));
        QCOMPARE(label->toolTip(), QStringLiteral("<focus>"));
        auto* name = label->parentWidget()->findChild<QLabel*>(QStringLiteral("memberName"));
        QVERIFY(name);
        QTRY_VERIFY(label->isVisible());
        QTRY_COMPARE(label->geometry().left(), name->geometry().right()
            + 1 + name->fontMetrics().horizontalAdvance(QStringLiteral("00")));
        QVERIFY(name->width() <= name->sizeHint().width());
        auto* heading = dialog.findChild<QLabel*>(QStringLiteral("selectUserLabel"));
        auto* count = dialog.findChild<QLabel*>(QStringLiteral("usersCountLabel"));
        auto* filterLabel = dialog.findChild<QLabel*>(QStringLiteral("filterUsersLabel"));
        QVERIFY(heading && count && filterLabel);
        QVERIFY(!heading->isVisible());
        QCOMPARE(count->mapTo(&dialog, QPoint()).y(), filterLabel->mapTo(&dialog, QPoint()).y());
        QVERIFY(dialog.windowTitle().contains(channel->display_name));
        setStatus(QJsonObject {{"text", "Updated"}});
        QVERIFY(label->text().contains(QStringLiteral(">Updated</span>")));
        QCOMPARE(label->toolTip(), QStringLiteral("Updated"));
        setStatus(QJsonObject {{"text", "Expired"}, {"expiresAt", "2020-01-01T00:00:00.000Z"}});
        QVERIFY(label->text().isEmpty());
        setStatus(QJsonObject {});
        QVERIFY(label->text().isEmpty());
    }

    void outOfChannelMentionIsTransientAndInvitable()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);
        BackendPost* original = channel->addPost(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaa")},
            {QStringLiteral("user_id"), QStringLiteral("self")},
            {QStringLiteral("channel_id"), channel->id},
            {QStringLiteral("create_at"), 10000},
            {QStringLiteral("message"), QStringLiteral("Hello @person00")},
        });
        QVERIFY(original);
        QVERIFY(original->isOwnPost());

        const QJsonObject ephemeral {
            {QStringLiteral("id"), QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb")},
            {QStringLiteral("type"), QStringLiteral("system_ephemeral")},
            {QStringLiteral("channel_id"), channel->id},
            {QStringLiteral("root_id"), QString()},
            {QStringLiteral("create_at"), 10001},
            {QStringLiteral("message"), QStringLiteral("User not in channel")},
            {QStringLiteral("props"), QJsonObject {
                {QStringLiteral("add_channel_member"), QJsonObject {
                    {QStringLiteral("post_id"), QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbb")},
                    {QStringLiteral("not_in_channel_user_ids"), QJsonArray {
                        QStringLiteral("person00")}},
                    {QStringLiteral("not_in_channel_usernames"), QJsonArray {
                        QStringLiteral("person00")}},
                    {QStringLiteral("not_in_groups_user_ids"), QJsonArray {}},
                    {QStringLiteral("not_in_groups_usernames"), QJsonArray {}},
                }},
            }},
        };

        // An unhandled structured event uses the normal notification fallback
        // rather than silently pretending that a signal was consumed.
        auto& ui = ServerUiService::instance(backend);
        QSignalSpy fallbackSpy(&ui, &ServerUiService::ephemeralMessageReceived);
        const QJsonObject frame {
            {QStringLiteral("post"), QString::fromUtf8(
                QJsonDocument(ephemeral).toJson(QJsonDocument::Compact))},
        };
        backend.handleEphemeralMessage(frame);
        QCOMPARE(fallbackSpy.count(), 1);
        QCOMPARE(fallbackSpy.at(0).at(0).toString(),
                 QStringLiteral("User not in channel"));

        ChatArea area(&account, *channel, QString(), false);
        // A matching chat explicitly accepts the event synchronously,
        // suppressing the generic notification without persisting the post.
        backend.handleEphemeralMessage(frame);
        QCOMPARE(fallbackSpy.count(), 1);
        WebSocketEventHandler handler(backend);
        handler.handleEphemeralMessage(frame);
        QCOMPARE(fallbackSpy.count(), 1);
        QCOMPARE(channel->postIdToPost.size(), 1);
        area.resize(700, 450);
        area.show();
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        PostWidget widget(account, *original, list->viewport(), &area);
        widget.show();
        widget.setEphemeralMentionNotice(ephemeral);
        // Replayed websocket data must not duplicate the attached banner.
        widget.setEphemeralMentionNotice(ephemeral);
        QCOMPARE(widget.findChildren<QWidget*>(
            QStringLiteral("ephemeralMentionNotice")).size(), 1);
        auto* label = widget.findChild<QLabel*>(
            QStringLiteral("ephemeralMentionText"));
        QVERIFY(label);
        QVERIFY(label->text().contains(QStringLiteral("@person00")));
        auto* button = widget.findChild<QToolButton*>(
            QStringLiteral("inviteMentionedUsersButton"));
        QVERIFY(button);
        QTRY_VERIFY(button->isEnabled());

        QCOMPARE(button->cursor().shape(), Qt::PointingHandCursor);
        QCOMPARE(button->focusPolicy(), Qt::StrongFocus);
        button->clearFocus();
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(button, &leave);
        const auto idle = button->grab().toImage();
        const QPoint center = button->rect().center();
        QEnterEvent enter(center, button->mapTo(button->window(), center), button->mapToGlobal(center));
        QApplication::sendEvent(button, &enter);
        QVERIFY(button->grab().toImage() != idle);
        QApplication::sendEvent(button, &leave);
        QCOMPARE(button->grab().toImage(), idle);

        QSignalSpy dismissed(&widget, &PostWidget::ephemeralInviteDismissed);
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE(dismissed.count(), 1);
        QCOMPARE(dismissed.at(0).at(0).toULongLong(), qulonglong(10000));
        QCOMPARE(server.additions, QStringList {QStringLiteral("person00")});
        QVERIFY(widget.findChild<QWidget*>(
            QStringLiteral("ephemeralMentionNotice"))->isHidden());
    }

    void rawEphemeralDispatchRoutesToConsumerOrFallback()
    {
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        auto* channel = makeChannel(backend);
        QVERIFY(channel);
        auto& ui = ServerUiService::instance(backend);
        QSignalSpy fallbackSpy(&ui, &ServerUiService::ephemeralMessageReceived);

        const auto frame = [](const QString& channelId, bool hasInvite) {
            QJsonObject post {
                {QStringLiteral("id"), QStringLiteral("eeeeeeeeeeeeeeeeeeeeeeeeee")},
                {QStringLiteral("type"), QStringLiteral("system_ephemeral")},
                {QStringLiteral("channel_id"), channelId},
                {QStringLiteral("create_at"), 6001},
                {QStringLiteral("message"), QStringLiteral("System guidance")},
            };
            if (hasInvite) {
                post.insert(QStringLiteral("props"), QJsonObject {
                    {QStringLiteral("add_channel_member"), QJsonObject {
                        {QStringLiteral("not_in_channel_user_ids"), QJsonArray {
                            QStringLiteral("person00")}},
                        {QStringLiteral("not_in_channel_usernames"), QJsonArray {
                            QStringLiteral("person00")}},
                    }},
                });
            }
            return QJsonObject {
                {QStringLiteral("post"), QString::fromUtf8(
                    QJsonDocument(post).toJson(QJsonDocument::Compact))}
            };
        };

        // Invalid input must not emit a protocol event. A valid but unhandled
        // post must reach the UI notification fallback.
        QSignalSpy protocolSpy(&backend, &Backend::serverEphemeralPost);
        backend.handleEphemeralMessage(QJsonObject {
            {QStringLiteral("post"), QStringLiteral("{invalid json")}
        });
        QCOMPARE(protocolSpy.count(), 0);
        QCOMPARE(fallbackSpy.count(), 0);
        backend.handleEphemeralMessage(frame(channel->id, true));
        QCOMPARE(protocolSpy.count(), 1);
        QCOMPARE(fallbackSpy.count(), 1);

        auto* area = new ChatArea(&account, *channel, QString(), false);
        backend.handleEphemeralMessage(frame(channel->id, true));
        QCOMPARE(protocolSpy.count(), 2);
        QCOMPARE(fallbackSpy.count(), 1);
        backend.handleEphemeralMessage(frame(channel->id, false));
        QCOMPARE(fallbackSpy.count(), 2);
        backend.handleEphemeralMessage(frame(QStringLiteral("another-channel"), true));
        QCOMPARE(fallbackSpy.count(), 3);

        // Retain the same editor/log and channel while exchanging the actual
        // session. This fixture has no materialized timeline rows yet.
        auto* editor = area->findChild<OutgoingPostCreator*>("outgoingPostCreator");
        auto* log = area->findChild<ChatLogWidget*>("listWidget");
        auto* send = area->findChild<QPushButton*>("sendButton");
        QVERIFY(!area->findChild<PostCollectionView*>());
        area->onActivate();
        channel->addPinnedPosts({"pin-a"}, {{"pin-a", QJsonObject{{"id", "pin-a"},
            {"channel_id", channel->id}, {"message", "Message A"}, {"create_at", 124}}}});
        auto* showPins = area->findChild<QToolButton*>("pinnedPostsButton");
        QVERIFY(showPins);
        showPins->click();
        auto* pinned = area->findChild<PostCollectionView*>();
        QVERIFY(editor && log && send && pinned);
        QCOMPARE(pinned->account(), &account);
        QCOMPARE(pinned->viewMode(), PostCollectionView::Mode::Pinned);
        editor->setPlainText(QStringLiteral("draft across reconnect"));
        QVERIFY(send->isEnabled());
        AccountTestSession::retire(account);
        QCOMPARE(area->session(), nullptr);
        QCOMPARE(area->findChild<PostCollectionView*>(), pinned);
        QVERIFY(!send->isEnabled());
        QCOMPARE(editor->toPlainText(), QStringLiteral("draft across reconnect"));
        backend.handleEphemeralMessage(frame(channel->id, true));
        QCOMPARE(fallbackSpy.count(), 4);
        backendSession.reset();

        backendSession = AccountTestSession::create(account);
        QCOMPARE(area->session(), backendSession.get());
        QCOMPARE(area->findChild<OutgoingPostCreator*>("outgoingPostCreator"), editor);
        QCOMPARE(area->findChild<ChatLogWidget*>("listWidget"), log);
        QCOMPARE(area->findChild<PostCollectionView*>(), pinned);
        QCOMPARE(editor->toPlainText(), QStringLiteral("draft across reconnect"));
        QVERIFY(send->isEnabled());
        // Registration follows QObject lifetime, including after rebinding.
        auto& newUi = ServerUiService::instance(*backendSession);
        QSignalSpy newFallback(&newUi, &ServerUiService::ephemeralMessageReceived);
        QSignalSpy newProtocol(backendSession.get(), &Backend::serverEphemeralPost);
        backendSession->handleEphemeralMessage(frame(channel->id, true));
        QCOMPARE(newProtocol.count(), 1);
        QCOMPARE(newFallback.count(), 0);
        delete area;
        backendSession->handleEphemeralMessage(frame(channel->id, true));
        QCOMPARE(newProtocol.count(), 2);
        QCOMPARE(newFallback.count(), 1);
    }

    void ephemeralHandlerOwnersAreGuardedDuringDispatch()
    {
        Backend backend;
        auto& ui = ServerUiService::instance(backend);
        const QJsonObject post {
            {QStringLiteral("type"), QStringLiteral("system_ephemeral")},
        };

        QObject first;
        QPointer<QObject> deletedOwner(new QObject);
        QObject unregisteredOwner;
        QObject last;
        int deletedCalls = 0;
        int unregisteredCalls = 0;
        int lastCalls = 0;

        ui.registerEphemeralPostHandler(&first, [&](const QJsonObject&) {
            delete deletedOwner.data();
            ui.unregisterEphemeralPostHandler(&unregisteredOwner);
            return false;
        });
        ui.registerEphemeralPostHandler(deletedOwner.data(),
            [&](const QJsonObject&) {
                ++deletedCalls;
                return true;
            });
        ui.registerEphemeralPostHandler(&unregisteredOwner,
            [&](const QJsonObject&) {
                ++unregisteredCalls;
                return true;
            });
        ui.registerEphemeralPostHandler(&last, [&](const QJsonObject&) {
            ++lastCalls;
            return true;
        });

        QVERIFY(ui.dispatchEphemeralPost(post));
        QVERIFY(deletedOwner.isNull());
        QCOMPARE(deletedCalls, 0);
        QCOMPARE(unregisteredCalls, 0);
        QCOMPARE(lastCalls, 1);

        // A later dispatch must remain valid after QObject destruction and
        // explicit unregistration, and must not resurrect stale callbacks.
        QVERIFY(ui.dispatchEphemeralPost(post));
        QCOMPARE(deletedCalls, 0);
        QCOMPARE(unregisteredCalls, 0);
        QCOMPARE(lastCalls, 2);

        QObject temporary;
        int temporaryCalls = 0;
        ui.registerEphemeralPostHandler(&temporary,
            [&](const QJsonObject&) {
                ++temporaryCalls;
                return false;
            });
        ui.unregisterEphemeralPostHandler(&temporary);
        QVERIFY(ui.dispatchEphemeralPost(post));
        QCOMPARE(temporaryCalls, 0);
    }

    void groupConstrainedMentionHasNoInviteAction()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);
        BackendPost* original = channel->addPost(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("cccccccccccccccccccccccccc")},
            {QStringLiteral("user_id"), QStringLiteral("self")},
            {QStringLiteral("channel_id"), channel->id},
            {QStringLiteral("create_at"), 20000},
            {QStringLiteral("message"), QStringLiteral("Hello @person01")},
        });
        QVERIFY(original);
        ChatArea area(&account, *channel, QString(), false);
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        PostWidget widget(account, *original, list->viewport(), &area);
        const QJsonObject ephemeral {
            {QStringLiteral("id"), QStringLiteral("dddddddddddddddddddddddddd")},
            {QStringLiteral("type"), QStringLiteral("system_ephemeral")},
            {QStringLiteral("channel_id"), channel->id},
            {QStringLiteral("root_id"), QString()},
            {QStringLiteral("create_at"), 20001},
            {QStringLiteral("props"), QJsonObject {
                {QStringLiteral("add_channel_member"), QJsonObject {
                    {QStringLiteral("post_id"), QStringLiteral("dddddddddddddddddddddddddd")},
                    {QStringLiteral("not_in_channel_user_ids"), QJsonArray {}},
                    {QStringLiteral("not_in_channel_usernames"), QJsonArray {}},
                    {QStringLiteral("not_in_groups_user_ids"), QJsonArray {
                        QStringLiteral("person01")}},
                    {QStringLiteral("not_in_groups_usernames"), QJsonArray {
                        QStringLiteral("person01")}},
                }},
            }},
        };
        widget.setEphemeralMentionNotice(ephemeral);
        auto* label = widget.findChild<QLabel*>(
            QStringLiteral("ephemeralMentionText"));
        QVERIFY(label);
        QVERIFY(label->text().contains(QStringLiteral("@person01")));
        QVERIFY(label->text().contains(QStringLiteral("group restrictions")));
        auto* button = widget.findChild<QToolButton*>(
            QStringLiteral("inviteMentionedUsersButton"));
        QVERIFY(button);
        QVERIFY(button->isHidden());
        QVERIFY(server.additions.isEmpty());
    }

    void membershipPolicySuppressesMentionInvite()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        BackendChannel* channel = makeChannel(backend);
        QVERIFY(channel);
        channel->membershipPolicyEnforced = true;
        BackendPost* original = channel->addPost(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("eeeeeeeeeeeeeeeeeeeeeeeeee")},
            {QStringLiteral("user_id"), QStringLiteral("self")},
            {QStringLiteral("channel_id"), channel->id},
            {QStringLiteral("create_at"), 30000},
            {QStringLiteral("message"), QStringLiteral("@person02")},
        });
        QVERIFY(original);
        ChatArea area(&account, *channel, QString(), false);
        auto* list = area.findChild<ChatLogWidget*>(QStringLiteral("listWidget"));
        QVERIFY(list);
        PostWidget widget(account, *original, list->viewport(), &area);
        widget.setEphemeralMentionNotice(QJsonObject {
            {QStringLiteral("id"), QStringLiteral("ffffffffffffffffffffffffff")},
            {QStringLiteral("type"), QStringLiteral("system_ephemeral")},
            {QStringLiteral("channel_id"), channel->id},
            {QStringLiteral("root_id"), QString()},
            {QStringLiteral("create_at"), 30001},
            {QStringLiteral("props"), QJsonObject {
                {QStringLiteral("add_channel_member"), QJsonObject {
                    {QStringLiteral("not_in_channel_user_ids"), QJsonArray {
                        QStringLiteral("person02")}},
                    {QStringLiteral("not_in_channel_usernames"), QJsonArray {
                        QStringLiteral("person02")}},
                }},
            }},
        });
        auto* label = widget.findChild<QLabel*>(
            QStringLiteral("ephemeralMentionText"));
        QVERIFY(label);
        QVERIFY(label->text().contains(QStringLiteral("@person02")));
        QVERIFY(label->text().contains(QStringLiteral("membership policy")));
        auto* button = widget.findChild<QToolButton*>(
            QStringLiteral("inviteMentionedUsersButton"));
        QVERIFY(button);
        QVERIFY(button->isHidden());
        QVERIFY(server.additions.isEmpty());
    }

    void headerMembersDialogIsReusedAndCanReopen()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);

        ChatArea area(&account, *channel, QString(), true);
        area.resize(700, 500);
        area.show();
        auto* membersButton = area.findChild<QToolButton*>(
            QStringLiteral("usersButton"));
        QVERIFY(membersButton);

        membersButton->click();
        // The concrete dialog subclass has no Q_OBJECT; QObject::findChild<T>
        // requires a meta-object on T. Query by its stable name as a QDialog.
        const QString dialogName = QStringLiteral("channelMembersDialog");
        const auto dialogs = [&area, &dialogName] {
            return area.findChildren<QDialog*>(
                dialogName, Qt::FindDirectChildrenOnly);
        };
        QTRY_COMPARE(dialogs().size(), 1);
        QPointer<QDialog> dialog = dialogs().first();
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());

        // Clicking the header again must activate the same dialog rather
        // than instantiate another virtualized list and launch new requests.
        membersButton->click();
        QApplication::processEvents();
        QCOMPARE(dialogs().size(), 1);
        QCOMPARE(dialogs().first(), dialog.data());

        dialog->close();
        QTRY_VERIFY(dialog.isNull());
        membersButton->click();
        QTRY_COMPARE(dialogs().size(), 1);
        auto* reopened = dialogs().first();
        QVERIFY(reopened);
        QVERIFY(reopened->isVisible());
        reopened->close();
    }

    void chatAndThreadMenusHaveResourceIcons()
    {
        MemberServer server;
        QVERIFY(server.start());
        SingleAccountTestSession fixture(QStringLiteral("fixture-account"));
        auto& [accountManager, account, backendSession, backend] = fixture;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        QVERIFY(channel);

        ChatArea chat(&account, *channel, QString(), false);
        const auto verifyIcon = [](QMenu* menu, const QString& name) {
            if (!menu) {
                return false;
            }
            for (QAction* action : menu->actions()) {
                if (action->objectName() == name) {
                    return !action->icon().isNull();
                }
            }
            return false;
        };
        QVERIFY(verifyIcon(chat.headerActionsMenu(),
            QStringLiteral("searchConversationAction")));
        QVERIFY(verifyIcon(chat.headerActionsMenu(),
            QStringLiteral("editChannelTopicAction")));
        QVERIFY(verifyIcon(chat.headerActionsMenu(),
            QStringLiteral("copyConversationReferenceAction")));
        QVERIFY(verifyIcon(chat.headerActionsMenu(),
            QStringLiteral("copyConversationLinkAction")));

        ChatArea thread(&account, *channel, QStringLiteral("thread-root"), nullptr);
        QVERIFY(verifyIcon(thread.headerActionsMenu(),
            QStringLiteral("searchConversationAction")));
        QVERIFY(verifyIcon(thread.headerActionsMenu(),
            QStringLiteral("copyConversationReferenceAction")));
        QVERIFY(verifyIcon(thread.headerActionsMenu(),
            QStringLiteral("copyConversationLinkAction")));
        QVERIFY(!thread.headerActionsMenu()->findChild<QAction*>(
            QStringLiteral("editChannelTopicAction")));
    }

    void malformedSuccessDoesNotAdmitMembership()
    {
        MemberServer server;
        QVERIFY(server.start());
        server.malformedMember = true;
        Backend backend;
        // Tests without login explicitly supply this Backend's server origin.
        backend.networkSession().setHost(server.baseUrl());
        auto* channel = makeChannel(backend);
        bool done = false;
        backend.addChannelMember(*channel, "person00", [&](bool success, const QString& error) {
            QVERIFY(!success);
            QVERIFY(!error.isEmpty());
            done = true;
        });
        QTRY_VERIFY(done);
        QVERIFY(channel->members.isEmpty());
    }
};

QTEST_MAIN(ChannelMemberInviteTest)
#include "ChannelMemberInviteTest.moc"
