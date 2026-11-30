#include <QtTest>

#include <QEvent>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStackedWidget>
#include <QSplitter>
#include <QSystemTrayIcon>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUuid>

#include "AvatarTestData.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Backend.h"
#include "backend/AccountManager.h"
#include "backend/Account.h"
#include "navigation/ViewNavigationSession.h"
#include "navigation/NavigationUiController.h"
#include "mainwindow.h"
#include "options/MLOptions.h"
#include "backend/AttachmentService.h"
#include "backend/ChannelReferenceService.h"
#include "backend/Storage.h"
#include "chat-area/post/PostPermalinkService.h"
#include "navigation/AppNavigationService.h"
#include "backend/types/BackendLoginData.h"

using namespace Mattermost;

namespace {

// Two independent local Mattermost API endpoints. This is a Backend-level
// integration fixture: no Docker, external network or credentials are needed.
class FakeMattermostServer final : public QTcpServer
{
public:
    explicit FakeMattermostServer(QByteArray userId)
        : id(std::move(userId))
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    QByteArray incoming = socket->property("received").toByteArray();
                    incoming += socket->readAll();
                    socket->setProperty("received", incoming);
                    if (!incoming.contains("\r\n\r\n")
                        || socket->property("replied").toBool())
                        return;
                    socket->setProperty("replied", true);

                    const QByteArray requestLine = incoming.left(incoming.indexOf("\r\n"));
                    QByteArray cookie;
                    for (const QByteArray& line : incoming.split('\n')) {
                        if (line.startsWith("Cookie:") || line.startsWith("cookie:"))
                            cookie = line.mid(7).trimmed();
                    }

                    QByteArray body;
                    QByteArray status = QByteArrayLiteral("200 OK");
                    const bool cacheableAvatar = !avatarCacheUserId.isEmpty()
                        && requestLine.startsWith("GET /api/v4/users/"
                            + avatarCacheUserId + "/image?_=1 ");
                    if (requestLine.startsWith("POST /api/v4/users/logout ")) {
                        ++logoutRequests;
                        body = QByteArrayLiteral("{}");
                    } else if (requestLine.startsWith("GET /api/v4/users/me ")) {
                        ++identityRequests;
                        identityCookies.append(cookie);
                        if (holdIdentity) return;
                        if (transientIdentityResponses > 0) {
                            --transientIdentityResponses;
                            status = transientIdentityStatus;
                            body = QByteArrayLiteral(R"({"message":"temporary outage"})");
                        } else if (rejectIdentity) {
                            status = QByteArrayLiteral("401 Unauthorized");
                            body = QByteArrayLiteral(R"({"message":"invalid token"})");
                        } else {
                            QString userId = QString::fromUtf8(id);
                            if (separateIdentitiesByToken) {
                                userId += cookie.contains("MMAUTHTOKEN=token-two")
                                    ? QStringLiteral("-two") : QStringLiteral("-one");
                            }
                            body = QJsonDocument(QJsonObject{
                                {QStringLiteral("id"), userId},
                                {QStringLiteral("username"), QStringLiteral("fixture")}
                            }).toJson(QJsonDocument::Compact);
                        }
                    } else if (requestLine.startsWith("GET /api/v4/config/client?format=old ")) {
                        ++clientConfigRequests;
                        clientConfigCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("SiteURL"),
                             QStringLiteral("https://canonical-%1.example.test")
                                 .arg(QString::fromUtf8(id))},
                            {QStringLiteral("EnablePermalinkPreviews"), QStringLiteral("true")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/posts/abcdefghijklmnopqrstuvwxyz ")) {
                        ++postLookupRequests;
                        postLookupCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("abcdefghijklmnopqrstuvwxyz")},
                            {QStringLiteral("channel_id"),
                             QStringLiteral("channel-") + QString::fromUtf8(id)},
                            {QStringLiteral("user_id"), QString::fromUtf8(id)},
                            {QStringLiteral("message"), QStringLiteral("origin-") + QString::fromUtf8(id)},
                            {QStringLiteral("create_at"), 1000.0}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/channels/channel-")
                               && requestLine.contains("/posts?")) {
                        // After resolving a cold post, PostRepository fetches
                        // a before/after slice. Return a valid empty page, not
                        // a channel record, and track both account-local reads.
                        ++contextPageRequests;
                        contextPageCookies.append(cookie);
                        body = QByteArrayLiteral(
                            R"({"posts":{},"order":[],"prev_post_id":"","next_post_id":""})");
                    } else if (requestLine.startsWith("GET /api/v4/channels/channel-")) {
                        ++channelLookupRequests;
                        channelLookupCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("channel-") + QString::fromUtf8(id)},
                            {QStringLiteral("team_id"), QStringLiteral("team-") + QString::fromUtf8(id)},
                            {QStringLiteral("type"), QStringLiteral("O")},
                            {QStringLiteral("name"), QStringLiteral("shared-channel")},
                            {QStringLiteral("display_name"), QStringLiteral("Distinct Channel")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/teams/team-")) {
                        ++teamLookupRequests;
                        teamLookupCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QStringLiteral("team-") + QString::fromUtf8(id)},
                            {QStringLiteral("name"), QStringLiteral("team-") + QString::fromUtf8(id)},
                            {QStringLiteral("display_name"), QStringLiteral("Distinct Team")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/files/shared-file ")
                               || requestLine.startsWith("GET /api/v4/files/legacy-file ")) {
                        ++fileRequests;
                        fileCookies.append(cookie);
                        body = QByteArrayLiteral("bytes-") + id;
                    } else if (requestLine.startsWith(
                                   "GET /api/v4/teams/name/shared-team/channels/name/shared-channel ")) {
                        ++referenceRequests;
                        referenceCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"), QString::fromUtf8(id) + QStringLiteral("-channel")},
                            {QStringLiteral("display_name"), QString::fromUtf8(id) + QStringLiteral(" Channel")}
                        }).toJson(QJsonDocument::Compact);
                    } else if (requestLine.startsWith("GET /api/v4/users?per_page=200&active=true&page=")) {
                        const bool secondPage = requestLine.contains("page=1 ");
                        ++userPageRequests;
                        const QString pageId = QString::fromUtf8(id)
                            + (secondPage ? QStringLiteral("-page-one")
                                          : QStringLiteral("-page-zero"));
                        body = QJsonDocument(QJsonArray {QJsonObject {
                            {QStringLiteral("id"), pageId},
                            {QStringLiteral("username"), pageId},
                        }}).toJson(QJsonDocument::Compact);
                        if (!secondPage)
                            ++pageZeroResponses;
                    } else if (requestLine.startsWith("GET /api/v4/users/me/teams ")
                               || requestLine.startsWith("GET /api/v4/users/me/channels ")
                               || requestLine.startsWith("GET /api/v4/plugins/webapp ")
                               || (requestLine.startsWith("GET /api/v4/users/")
                                   && requestLine.contains("/channel_members?"))) {
                        // Account-owned startup also loads its catalog and sidebar.
                        // This fixture has no teams, memberships or webapp plugins.
                        body = QByteArrayLiteral("[]");
                    } else if (requestLine.startsWith("GET /api/v4/users/")
                               && requestLine.contains("/preferences ")) {
                        ++preferencesRequests;
                        preferenceCookies.append(cookie);
                        if (rejectPreferences) {
                            status = QByteArrayLiteral("401 Unauthorized");
                            body = QByteArrayLiteral(R"({"message":"unauthorized"})");
                        } else {
                            body = QByteArrayLiteral("[]");
                        }
                    } else if (cacheableAvatar) {
                        ++avatarCacheRequests;
                        avatarCacheCookies.append(cookie);
                        const auto avatar = makeAvatarTestData(
                            cookie.contains("MMAUTHTOKEN=token-two") ? Qt::blue : Qt::red, 24);
                        body = avatar.bytes();
                    } else if (requestLine.startsWith("GET /api/v4/users/")
                               && requestLine.contains("/image?")) {
                        // Avatar requests are not profile lookups. The fixture
                        // has no avatar image; use a real missing-image response.
                        status = QByteArrayLiteral("404 Not Found");
                        body = QByteArrayLiteral("{}");
                    } else if (requestLine.startsWith("POST /api/v4/users/status/ids ")) {
                        body = QByteArrayLiteral("[]");
                    } else if (requestLine.startsWith("GET /api/v4/users/")) {
                        ++profileRequests;
                        profileCookies.append(cookie);
                        body = QJsonDocument(QJsonObject {
                            {QStringLiteral("id"),
                             QString::fromUtf8(id) + QStringLiteral("-profile")},
                            {QStringLiteral("username"),
                             QStringLiteral("independent-profile")}
                        }).toJson(QJsonDocument::Compact);
                    } else {
                        status = QByteArrayLiteral("404 Not Found");
                        body = QByteArrayLiteral("{}");
                    }

                    // The second and subsequent file requests are streaming
                    // downloads. Deliberately attempt to poison Qt's automatic
                    // cookie jar; these cookies must never reach later requests.
                    const QByteArray setCookie =
                        requestLine.startsWith("GET /api/v4/files/shared-file ")
                            && fileRequests >= 2
                            ? QByteArrayLiteral("Set-Cookie: STREAMONLY=")
                                + id + QByteArrayLiteral("\r\n")
                            : QByteArray();
                    const QByteArray cacheControl =
                        (cacheableAvatar
                         || requestLine.startsWith("GET /api/v4/files/legacy-file "))
                            ? QByteArrayLiteral("Cache-Control: private, max-age=3600\r\n")
                            : QByteArray();
                    const QByteArray response = QByteArrayLiteral("HTTP/1.1 ")
                        + status
                        + (cacheableAvatar
                            ? QByteArrayLiteral("\r\nContent-Type: image/png\r\n")
                            : QByteArrayLiteral("\r\nContent-Type: application/json\r\n"))
                        + setCookie + cacheControl
                        + QByteArrayLiteral("Connection: close"
                                            "\r\nContent-Length: ")
                        + QByteArray::number(body.size())
                        + QByteArrayLiteral("\r\n\r\n") + body;
                    if (holdSecondUserPage
                        && requestLine.startsWith("GET /api/v4/users?per_page=200&active=true&page=1 ")) {
                        heldSecondPages.append(qMakePair(QPointer<QTcpSocket>(socket), response));
                        return;
                    }
                    socket->write(response);
                    socket->disconnectFromHost();
                });
            }
        });
    }

    QString origin() const
    {
        return QStringLiteral("http://127.0.0.1:%1/").arg(serverPort());
    }

    void releaseSecondUserPages()
    {
        holdSecondUserPage = false;
        const auto held = std::move(heldSecondPages);
        heldSecondPages.clear();
        for (const auto& item : held) {
            if (!item.first)
                continue;
            item.first->write(item.second);
            item.first->disconnectFromHost();
        }
    }

    QByteArray id;
    bool holdIdentity = false;
    bool rejectIdentity = false;
    int transientIdentityResponses = 0;
    QByteArray transientIdentityStatus = QByteArrayLiteral("503 Service Unavailable");
    bool rejectPreferences = false;
    bool separateIdentitiesByToken = false;
    bool holdSecondUserPage = false;
    int userPageRequests = 0;
    int pageZeroResponses = 0;
    QVector<QPair<QPointer<QTcpSocket>, QByteArray>> heldSecondPages;
    int identityRequests = 0;
    int logoutRequests = 0;
    int preferencesRequests = 0;
    int profileRequests = 0;
    QByteArray avatarCacheUserId;
    int avatarCacheRequests = 0;
    QList<QByteArray> avatarCacheCookies;
    int clientConfigRequests = 0;
    int postLookupRequests = 0;
    int channelLookupRequests = 0;
    int contextPageRequests = 0;
    QList<QByteArray> contextPageCookies;
    int teamLookupRequests = 0;
    QList<QByteArray> clientConfigCookies;
    QList<QByteArray> postLookupCookies;
    QList<QByteArray> channelLookupCookies;
    QList<QByteArray> teamLookupCookies;
    int fileRequests = 0;
    int referenceRequests = 0;
    QList<QByteArray> fileCookies;
    QList<QByteArray> referenceCookies;
    QList<QByteArray> identityCookies;
    QList<QByteArray> preferenceCookies;
    QList<QByteArray> profileCookies;
};

BackendLoginData credentials(const FakeMattermostServer& server,
                             const QString& token)
{
    BackendLoginData data;
    data.domain = server.origin();
    data.username = token;
    data.token = token;
    return data;
}

void checkCookies(const QList<QByteArray>& cookies,
                  const QByteArray& ownToken, const QByteArray& otherToken)
{
    QVERIFY(!cookies.isEmpty());
    for (const QByteArray& cookie : cookies) {
        QVERIFY2(cookie.contains("MMAUTHTOKEN=" + ownToken),
                 "The API request lacked its own server session token");
        QVERIFY2(!cookie.contains(otherToken),
                 "An API request leaked another server's authentication");
    }
}
// Most accounts start in exclusive profiles. This fixture intentionally
// exercises two simultaneously connected sessions, so opt into a shared
// profile explicitly rather than relying on implicit grouping at login.
// Test-only split login adapter. Production never registers a Backend.
Backend* beginFixtureLogin(AccountManager& manager, const QString& id = {})
{
    auto* item = id.isEmpty() ? manager.createAccount() : manager.account(id);
    return item ? item->beginLogin() : nullptr;
}

Account* finishFixtureLogin(Backend* session, const QString& login,
                            const QString& display, const QString& expectedId = {},
                            bool persistToken = true)
{
    auto* item = session ? qobject_cast<Account*>(session->parent()) : nullptr;
    if (!item || (!expectedId.isEmpty() && item->id() != expectedId))
        return nullptr;
    if (item->backend() != session && item->pendingBackend() != session)
        return nullptr;
    return item->finishLogin(login, display, persistToken) ? item : nullptr;
}

bool activateSimultaneousProfile(AccountManager& manager,
                                 const QStringList& accountIds)
{
    WorkspaceLayout layout = manager.layout();
    WorkspaceLayout::Profile profile;
    profile.id = QStringLiteral("test-simultaneous");
    profile.name = QStringLiteral("Simultaneous");
    profile.accountIds = accountIds;
    WorkspaceLayout::View view;
    view.id = QStringLiteral("test-combined-view");
    view.profileId = profile.id;
    view.name = QStringLiteral("Both");
    view.accountIds = accountIds;
    layout.profiles.append(profile);
    layout.views.append(view);
    layout.activeViewId = view.id;
    QString error;
    const bool result = manager.applyLayoutEdits(layout, &error);
    if (!result)
        qWarning() << "Could not configure simultaneous test View:" << error;
    return result;
}

} // namespace

class BackendMultiServerLoginTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("backend-multi-server-login-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

    void savedTokenVerificationClassifiesGatewayAndServerOutages()
    {
        // Verify each Backend request is independent and transient gateway
        // errors preserve credentials; the retry policy is owned by AccountManager.
        for (const QByteArray& status : {QByteArrayLiteral("503 Service Unavailable"),
                                        QByteArrayLiteral("403 Forbidden"),
                                        QByteArrayLiteral("404 Not Found")}) {
            FakeMattermostServer server(QByteArrayLiteral("vpn-user"));
            server.transientIdentityStatus = status;
            server.transientIdentityResponses = 1;
            QVERIFY(server.listen(QHostAddress::LocalHost));

            Backend backend;
            const BackendLoginData saved = credentials(
                server, QStringLiteral("saved-work-vpn-token"));
            bool completed = false;
            bool restored = false;
            int attempts = 0;
            std::function<void()> verify;
            verify = [&] {
                ++attempts;
                backend.login(saved, [&](const QString& token) {
                    restored = !token.isEmpty();
                    if (restored || !backend.lastLoginFailureTransient())
                        completed = true;
                    else
                        QTimer::singleShot(0, &backend, verify);
                });
            };
            verify();
            QTRY_VERIFY_WITH_TIMEOUT(completed, 7500);
            QVERIFY(restored);
            QCOMPARE(attempts, 2);
            QCOMPARE(server.identityRequests, 2);
            QVERIFY(backend.loggedIn());
            QCOMPARE(backend.getLoginUser().id, QStringLiteral("vpn-user"));
        }
    }

    void concurrentlyAuthenticatesTwoIndependentBackends()
    {
        FakeMattermostServer serverOne(QByteArrayLiteral("user-one"));
        FakeMattermostServer serverTwo(QByteArrayLiteral("user-two"));
        QVERIFY(serverOne.listen(QHostAddress::LocalHost));
        QVERIFY(serverTwo.listen(QHostAddress::LocalHost));

        AccountManager sessions;
        Backend* backendOne = beginFixtureLogin(sessions);
        Backend* backendTwo = beginFixtureLogin(sessions);
        QCOMPARE(sessions.findChildren<Backend*>().size(), 2);
        QVERIFY(sessions.registeredBackends().isEmpty());
        QVERIFY(!sessions.accountForBackend(backendOne));
        auto* candidateOne = qobject_cast<Account*>(backendOne->parent());
        auto* candidateTwo = qobject_cast<Account*>(backendTwo->parent());
        QVERIFY(candidateOne && candidateTwo && candidateOne != candidateTwo);
        const QString candidateId = candidateOne->id();
        QVERIFY(!candidateOne->record());
        QCOMPARE(sessions.account(candidateId), candidateOne);
        QCOMPARE(sessions.account(candidateTwo->id()), candidateTwo);
        QVERIFY(sessions.allAccounts().isEmpty());
        const BackendLoginData loginOne =
            credentials(serverOne, QStringLiteral("token-one"));
        const BackendLoginData loginTwo =
            credentials(serverTwo, QStringLiteral("token-two"));

        bool firstComplete = false;
        bool secondComplete = false;
        QString tokenOne;
        QString tokenTwo;
        backendOne->login(loginOne, [&](const QString& token) {
            tokenOne = token;
            firstComplete = true;
        });
        backendTwo->login(loginTwo, [&](const QString& token) {
            tokenTwo = token;
            secondComplete = true;
        });

        QTRY_VERIFY(firstComplete && secondComplete);
        QCOMPARE(tokenOne, loginOne.token);
        QCOMPARE(tokenTwo, loginTwo.token);
        QVERIFY(backendOne->loggedIn());
        QVERIFY(backendTwo->loggedIn());
        QVERIFY(backendOne->getStorage().loginUser);
        QVERIFY(backendTwo->getStorage().loginUser);
        QCOMPARE(backendOne->getStorage().loginUser->id,
                 QStringLiteral("user-one"));
        QCOMPARE(backendTwo->getStorage().loginUser->id,
                 QStringLiteral("user-two"));

        Account* accountOne = finishFixtureLogin(
            backendOne, loginOne.username, QStringLiteral("One"));
        Account* accountTwo = finishFixtureLogin(
            backendTwo, loginTwo.username, QStringLiteral("Two"));
        QCOMPARE(accountOne, candidateOne);
        QCOMPARE(accountTwo, candidateTwo);
        QCOMPARE(accountOne->id(), candidateId);
        QVERIFY(accountOne->record());
        QVERIFY(activateSimultaneousProfile(
            sessions, QStringList({accountOne->id(), accountTwo->id()})));
        QCOMPARE(finishFixtureLogin(
            backendOne, loginOne.username, QStringLiteral("One")),
            accountOne);
        QCOMPARE(sessions.registeredBackends().size(), 2);
        const auto registered = sessions.registeredBackends();
        QCOMPARE(registered.size(), 2);
        QCOMPARE(registered.at(0), backendOne);
        QCOMPARE(registered.at(1), backendTwo);
        QCOMPARE(sessions.activeBackend(), backendOne);
        QCOMPARE(sessions.findAccount(serverOne.origin(), QStringLiteral("user-one")),
                 backendOne);
        QCOMPARE(sessions.findAccount(serverTwo.origin(), QStringLiteral("user-two")),
                 backendTwo);
        QCOMPARE(sessions.findAccount(serverOne.origin().chopped(1),
                                      QStringLiteral("user-one")), backendOne);
        QVERIFY(!sessions.findAccount(serverTwo.origin(), QStringLiteral("user-one")));
        QVERIFY(sessions.selectAccount(accountTwo->id()));
        QCOMPARE(sessions.activeBackend(), backendTwo);
        QVERIFY(sessions.selectAccount(accountOne->id()));
        QCOMPARE(sessions.activeBackend(), backendOne);

        // Each Backend's preferences request must use its own server host
        // and authentication, without any ambient global HTTP identity.
        // Backend loads flagged posts at login; the account-owned sidebar
        // independently loads its visibility and activity preferences.
        QTRY_COMPARE(serverOne.preferencesRequests, 2);
        QTRY_COMPARE(serverTwo.preferencesRequests, 2);
        QCOMPARE(serverOne.identityRequests, 1);
        QCOMPARE(serverTwo.identityRequests, 1);
        checkCookies(serverOne.identityCookies, "token-one", "token-two");
        checkCookies(serverTwo.identityCookies, "token-two", "token-one");
        checkCookies(serverOne.preferenceCookies, "token-one", "token-two");
        checkCookies(serverTwo.preferenceCookies, "token-two", "token-one");

        backendOne->retrieveUserPreferences();
        backendTwo->retrieveUserPreferences();
        QTRY_COMPARE(serverOne.preferencesRequests, 3);
        QTRY_COMPARE(serverTwo.preferencesRequests, 3);
        checkCookies(serverOne.preferenceCookies, "token-one", "token-two");
        checkCookies(serverTwo.preferenceCookies, "token-two", "token-one");

        // Both accounts perform normal Backend API operations. They must
        // retrieve different server-local profiles, not just use different headers.
        QString firstProfile;
        QString secondProfile;
        backendOne->retrieveUser(QStringLiteral("shared-profile-id"),
                                [&](const BackendUser& user) {
            firstProfile = user.id;
        });
        backendTwo->retrieveUser(QStringLiteral("shared-profile-id"),
                                [&](const BackendUser& user) {
            secondProfile = user.id;
        });
        QTRY_COMPARE(firstProfile, QStringLiteral("user-one-profile"));
        QTRY_COMPARE(secondProfile, QStringLiteral("user-two-profile"));
        QCOMPARE(serverOne.profileRequests, 1);
        QCOMPARE(serverTwo.profileRequests, 1);
        checkCookies(serverOne.profileCookies, "token-one", "token-two");
        checkCookies(serverTwo.profileCookies, "token-two", "token-one");

        // AttachmentService uses the Backend's HTTP transport (one manager,
        // queue and disk-cache partition per account). The other service
        // retains an error-local connector for expected 404 misses.
        QByteArray firstFile;
        QByteArray secondFile;
        AttachmentService::instance(*backendOne).retrieveFile(
            QStringLiteral("shared-file"),
            [&](const QByteArray& data) { firstFile = data; });
        AttachmentService::instance(*backendTwo).retrieveFile(
            QStringLiteral("shared-file"),
            [&](const QByteArray& data) { secondFile = data; });
        QTRY_COMPARE(firstFile, QByteArrayLiteral("bytes-user-one"));
        QTRY_COMPARE(secondFile, QByteArrayLiteral("bytes-user-two"));
        QCOMPARE(serverOne.fileRequests, 1);
        QCOMPARE(serverTwo.fileRequests, 1);
        checkCookies(serverOne.fileCookies, "token-one", "token-two");
        checkCookies(serverTwo.fileCookies, "token-two", "token-one");

        QTemporaryDir output;
        QVERIFY(output.isValid());
        for (int iteration = 0; iteration < 2; ++iteration) {
            const QString firstPath = output.filePath(
                QStringLiteral("first-%1.bin").arg(iteration));
            const QString secondPath = output.filePath(
                QStringLiteral("second-%1.bin").arg(iteration));
            bool firstSaved = false;
            bool secondSaved = false;
            QString firstError;
            QString secondError;
            QVERIFY(AttachmentService::instance(*backendOne).downloadToFile(
                QStringLiteral("shared-file"), firstPath, {},
                [&](const QString& error) {
                    firstError = error;
                    firstSaved = true;
                }));
            QVERIFY(AttachmentService::instance(*backendTwo).downloadToFile(
                QStringLiteral("shared-file"), secondPath, {},
                [&](const QString& error) {
                    secondError = error;
                    secondSaved = true;
                }));
            QTRY_VERIFY(firstSaved && secondSaved);
            QVERIFY2(firstError.isEmpty(), qPrintable(firstError));
            QVERIFY2(secondError.isEmpty(), qPrintable(secondError));
            QFile firstSavedFile(firstPath);
            QFile secondSavedFile(secondPath);
            QVERIFY(firstSavedFile.open(QIODevice::ReadOnly));
            QVERIFY(secondSavedFile.open(QIODevice::ReadOnly));
            QCOMPARE(firstSavedFile.readAll(), QByteArrayLiteral("bytes-user-one"));
            QCOMPARE(secondSavedFile.readAll(), QByteArrayLiteral("bytes-user-two"));
        }
        QCOMPARE(serverOne.fileRequests, 3);
        QCOMPARE(serverTwo.fileRequests, 3);
        checkCookies(serverOne.fileCookies, "token-one", "token-two");
        checkCookies(serverTwo.fileCookies, "token-two", "token-one");
        for (const QByteArray& cookie : serverOne.fileCookies)
            QVERIFY(!cookie.contains("STREAMONLY"));
        for (const QByteArray& cookie : serverTwo.fileCookies)
            QVERIFY(!cookie.contains("STREAMONLY"));

        // Backend::retrieveFile() previously kept a second, process-wide
        // disk cache keyed only by file ID. It must now use the owning
        // AttachmentService's HTTP cache and never mix equal IDs across origins.
        // A distinct path avoids prewarming this check in the earlier downloads.
        QByteArray firstLegacyFile;
        QByteArray secondLegacyFile;
        backendOne->retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { firstLegacyFile = data; });
        backendTwo->retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { secondLegacyFile = data; });
        QTRY_COMPARE(firstLegacyFile, QByteArrayLiteral("bytes-user-one"));
        QTRY_COMPARE(secondLegacyFile, QByteArrayLiteral("bytes-user-two"));
        QCOMPARE(serverOne.fileRequests, 4);
        QCOMPARE(serverTwo.fileRequests, 4);

        // A second read should use each account's own cached content rather
        // than a shared last-writer entry or another network fetch.
        QByteArray firstCachedFile;
        QByteArray secondCachedFile;
        backendOne->retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { firstCachedFile = data; });
        backendTwo->retrieveFile(QStringLiteral("legacy-file"),
            [&](const QByteArray& data) { secondCachedFile = data; });
        QTRY_COMPARE(firstCachedFile, QByteArrayLiteral("bytes-user-one"));
        QTRY_COMPARE(secondCachedFile, QByteArrayLiteral("bytes-user-two"));
        QCOMPARE(serverOne.fileRequests, 4);
        QCOMPARE(serverTwo.fileRequests, 4);

        QString firstChannel;
        QString secondChannel;
        ChannelReferenceService::instance(*backendOne).resolve(
            QStringLiteral("shared-team"), QStringLiteral("shared-channel"),
            [&](const QString& name) { firstChannel = name; });
        ChannelReferenceService::instance(*backendTwo).resolve(
            QStringLiteral("shared-team"), QStringLiteral("shared-channel"),
            [&](const QString& name) { secondChannel = name; });
        QTRY_COMPARE(firstChannel, QStringLiteral("user-one Channel"));
        QTRY_COMPARE(secondChannel, QStringLiteral("user-two Channel"));
        QCOMPARE(serverOne.referenceRequests, 1);
        QCOMPARE(serverTwo.referenceRequests, 1);
        checkCookies(serverOne.referenceCookies, "token-one", "token-two");
        checkCookies(serverTwo.referenceCookies, "token-two", "token-one");

        // The canonical SiteURL used for native forwarding is independent
        // of the most recently authenticated server's connection origin.
        // Login/startup may independently fetch the client configuration.
        // Count only the additional requests caused by permalink resolution.
        const int firstConfigBaseline = serverOne.clientConfigRequests;
        const int secondConfigBaseline = serverTwo.clientConfigRequests;
        QString firstPermalink;
        QString secondPermalink;
        QString firstLinkError;
        QString secondLinkError;
        PostPermalinkService::instance(*backendOne).resolve(
            QStringLiteral("abcdefghijklmnopqrstuvwxyz"), QStringLiteral("shared-team"), true,
            [&](const QString& url, const QString& error) {
                firstPermalink = url;
                firstLinkError = error;
            });
        PostPermalinkService::instance(*backendTwo).resolve(
            QStringLiteral("abcdefghijklmnopqrstuvwxyz"), QStringLiteral("shared-team"), true,
            [&](const QString& url, const QString& error) {
                secondPermalink = url;
                secondLinkError = error;
            });
        QTRY_VERIFY(!firstPermalink.isEmpty() && !secondPermalink.isEmpty());
        QVERIFY(firstLinkError.isEmpty());
        QVERIFY(secondLinkError.isEmpty());
        QVERIFY(firstPermalink.startsWith(
            QStringLiteral("https://canonical-user-one.example.test/")));
        QVERIFY(secondPermalink.startsWith(
            QStringLiteral("https://canonical-user-two.example.test/")));
        QCOMPARE(serverOne.clientConfigRequests, firstConfigBaseline + 1);
        QCOMPARE(serverTwo.clientConfigRequests, secondConfigBaseline + 1);
        checkCookies(serverOne.clientConfigCookies, "token-one", "token-two");
        checkCookies(serverTwo.clientConfigCookies, "token-two", "token-one");

        // Neither server has the post's channel or team in Storage. Cold
        // navigation must first fetch the post, channel, and team through
        // the owning Backend; equal post IDs must not cross account boundaries.
        AppNavigationService::instance(*backendOne).openPost(QStringLiteral("abcdefghijklmnopqrstuvwxyz"));
        AppNavigationService::instance(*backendTwo).openPost(QStringLiteral("abcdefghijklmnopqrstuvwxyz"));
        QTRY_VERIFY(backendOne->getStorage().getChannelById(
            QStringLiteral("channel-user-one")) != nullptr);
        QTRY_VERIFY(backendTwo->getStorage().getChannelById(
            QStringLiteral("channel-user-two")) != nullptr);
        QVERIFY(!backendOne->getStorage().getChannelById(
            QStringLiteral("channel-user-two")));
        QVERIFY(!backendTwo->getStorage().getChannelById(
            QStringLiteral("channel-user-one")));
        // Cold navigation first resolves the missing post; the forced
        // around-post context subsequently validates that same post via
        // PostRepository::loadPost(). Both reads must stay on the owner.
        QTRY_COMPARE(serverOne.postLookupRequests, 2);
        QTRY_COMPARE(serverTwo.postLookupRequests, 2);
        QTRY_COMPARE(serverOne.channelLookupRequests, 1);
        QTRY_COMPARE(serverTwo.channelLookupRequests, 1);
        QTRY_COMPARE(serverOne.contextPageRequests, 2);
        QTRY_COMPARE(serverTwo.contextPageRequests, 2);
        QTRY_COMPARE(serverOne.teamLookupRequests, 1);
        QTRY_COMPARE(serverTwo.teamLookupRequests, 1);
        checkCookies(serverOne.postLookupCookies, "token-one", "token-two");
        checkCookies(serverTwo.postLookupCookies, "token-two", "token-one");
        checkCookies(serverOne.channelLookupCookies, "token-one", "token-two");
        checkCookies(serverTwo.channelLookupCookies, "token-two", "token-one");
        checkCookies(serverOne.contextPageCookies, "token-one", "token-two");
        checkCookies(serverTwo.contextPageCookies, "token-two", "token-one");
        checkCookies(serverOne.teamLookupCookies, "token-one", "token-two");
        checkCookies(serverTwo.teamLookupCookies, "token-two", "token-one");

        // Resetting one Backend must leave the other account able to make
        // fresh, authenticated requests. Do not assert a preferences count:
        // other services can independently refresh preferences in the background.
        QPointer<Backend> firstGuard = backendOne;
        QSignalSpy retirement(&sessions, &AccountManager::sessionRetirementRequested);
        // Auth expiry is handled even with no MainWindow attached.
        emit backendOne->authenticationExpired();
        QCOMPARE(retirement.count(), 1);
        QVERIFY(sessions.isRetiring(backendOne));
        QVERIFY(!backendOne->loggedIn());
        QCOMPARE(accountOne->backend(), backendOne);
        QVERIFY(backendOne->getStorage().loginUser);
        QVERIFY(!sessions.requestLogout(*backendOne, true));
        sessions.finishSessionRetirement(accountOne, backendOne);
        sessions.finishSessionRetirement(accountOne, backendOne);
        QTRY_VERIFY(!accountOne->backend());
        QTRY_VERIFY(firstGuard.isNull());
        sessions.onNetworkChanged();
        QCOMPARE(accountOne->state(), AccountConnectionState::AuthenticationRequired);
        QVERIFY(!accountOne->pendingBackend());
        QVERIFY(backendTwo->loggedIn());
        // Session-ending invalidates only this registration. The second
        // account stays selected and retains all its Storage and transports.
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QCOMPARE(sessions.registeredBackends().first(), backendTwo);
        QVERIFY(sessions.activeBackend() == nullptr); // Offline selection remains.
        QVERIFY(!sessions.findAccount(serverOne.origin(), QStringLiteral("user-one")));
        QCOMPARE(sessions.findAccount(serverTwo.origin(), QStringLiteral("user-two")),
                 backendTwo);
        QVERIFY(!accountOne->backend());
        QString profileAfterOtherReset;
        backendTwo->retrieveUser(QStringLiteral("after-other-backend-reset"),
                                [&](const BackendUser& user) {
            profileAfterOtherReset = user.id;
        });
        QTRY_COMPARE(profileAfterOtherReset, QStringLiteral("user-two-profile"));
        checkCookies(serverTwo.profileCookies, "token-two", "token-one");
    }

    void explicitDisconnectSuspendsSessionWithoutLogoutOrAutoReconnect()
    {
        FakeMattermostServer server(QByteArrayLiteral("manual-disconnect"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager sessions;
        Backend* backend = beginFixtureLogin(sessions);
        bool ready = false;
        backend->login(credentials(server, QStringLiteral("manual-token")),
                       [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        Account* account = finishFixtureLogin(
            backend, QStringLiteral("user"), QStringLiteral("Office"));
        QVERIFY(account);
        QCOMPARE(sessions.registeredBackends().size(), 1);
        auto* storage = account->storage();
        QCOMPARE(storage, &backend->getStorage());
        QVERIFY(storage->loginUser);
        const QString userId = storage->loginUser->id;
        const QString endpoint = storage->serverEndpoint();
        QPointer<BackendUser> cachedUser(storage->loginUser);
        const QString teamId = QStringLiteral("offline-team");
        const QString channelId = QStringLiteral("offline-channel");
        const QString postId = QStringLiteral("offline-post");
        auto* team = storage->addTeam(QJsonObject{
            {QStringLiteral("id"), teamId},
        });
        QVERIFY(team);
        auto* channel = storage->addOwnChannel(QJsonObject{
            {QStringLiteral("id"), channelId},
            {QStringLiteral("team_id"), teamId},
            {QStringLiteral("type"), QStringLiteral("O")},
        });
        QVERIFY(channel);
        auto* post = channel->addPost(QJsonObject{
            {QStringLiteral("id"), postId},
            {QStringLiteral("channel_id"), channelId},
            {QStringLiteral("user_id"), userId},
            {QStringLiteral("message"), QStringLiteral("Cached offline")},
        });
        QVERIFY(post);
        QPointer<BackendChannel> cachedChannel(channel);
        QPointer<Backend> retiredBackend(backend);
        QSignalSpy suspended(&sessions, &AccountManager::sessionRetirementRequested);
        const int logoutBaseline = server.logoutRequests;
        QVERIFY(sessions.disconnectAccount(account->id()));
        QCOMPARE(suspended.count(), 1);
        QCOMPARE(account->state(), AccountConnectionState::Disconnected);
        QVERIFY(!sessions.disconnectAccount(account->id()));
        QCOMPARE(server.logoutRequests, logoutBaseline);
        sessions.finishSessionRetirement(account, backend);
        QCOMPARE(sessions.registeredBackends().size(), 0);
        QVERIFY(!account->backend());
        QCoreApplication::sendPostedEvents(backend, QEvent::DeferredDelete);
        QVERIFY(retiredBackend.isNull());
        QCOMPARE(account->storage(), storage);
        QVERIFY(cachedUser);
        QCOMPARE(storage->getUserById(userId), cachedUser.data());
        QVERIFY(cachedChannel);
        QCOMPARE(storage->getChannelById(channelId), cachedChannel.data());
        QCOMPARE(cachedChannel->postIdToPost.value(postId), post);
        QCOMPARE(post->message, QStringLiteral("Cached offline"));
        QCOMPARE(post->author, static_cast<const BackendUser*>(cachedUser.data()));
        QCOMPARE(storage->serverEndpoint(), endpoint);
        sessions.restoreActiveProfile();
        const int identityBaseline = server.identityRequests;
        sessions.onNetworkChanged();
        // A manual pause survives active-profile reconciliation and network
        // change hints, so no implicit login or WebSocket retry can undo it.
        QCOMPARE(server.identityRequests, identityBaseline);
        QCOMPARE(account->state(), AccountConnectionState::Disconnected);
        QVERIFY(!account->pendingBackend());
        QCOMPARE(server.logoutRequests, logoutBaseline);
    }

    void userPageCompletionIsIndependentAcrossTwoServers()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("paged-one"));
        FakeMattermostServer secondServer(QByteArrayLiteral("paged-two"));
        firstServer.holdSecondUserPage = true;
        secondServer.holdSecondUserPage = true;
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));

        Backend first;
        Backend second;
        bool firstReady = false;
        bool secondReady = false;
        first.login(credentials(firstServer, QStringLiteral("first-token")),
                    [&](const QString& token) { firstReady = !token.isEmpty(); });
        second.login(credentials(secondServer, QStringLiteral("second-token")),
                     [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        first.getStorage().totalUsersCount = 200;
        second.getStorage().totalUsersCount = 200;
        QSignalSpy firstDone(&first, &Backend::onAllUsers);
        QSignalSpy secondDone(&second, &Backend::onAllUsers);
        QVERIFY(firstDone.isValid());
        QVERIFY(secondDone.isValid());

        first.retrieveAllUsers();
        second.retrieveAllUsers();
        // Wait for both first-page callbacks to execute before allowing
        // either server's second page. The old static counter would report
        // completion after the two first pages, regardless of account.
        QTRY_VERIFY(first.getStorage().getUserById(
            QStringLiteral("paged-one-page-zero")) != nullptr);
        QTRY_VERIFY(second.getStorage().getUserById(
            QStringLiteral("paged-two-page-zero")) != nullptr);
        QTRY_COMPARE(firstServer.heldSecondPages.size(), 1);
        QTRY_COMPARE(secondServer.heldSecondPages.size(), 1);
        QCOMPARE(firstDone.count(), 0);
        QCOMPARE(secondDone.count(), 0);

        firstServer.releaseSecondUserPages();
        secondServer.releaseSecondUserPages();
        QTRY_COMPARE(firstDone.count(), 1);
        QTRY_COMPARE(secondDone.count(), 1);
        QVERIFY(first.getStorage().getUserById(
            QStringLiteral("paged-one-page-one")) != nullptr);
        QVERIFY(second.getStorage().getUserById(
            QStringLiteral("paged-two-page-one")) != nullptr);
        QVERIFY(!first.getStorage().getUserById(
            QStringLiteral("paged-two-page-one")));
        QVERIFY(!second.getStorage().getUserById(
            QStringLiteral("paged-one-page-one")));
    }

    void avatarsUseAccountDiskCacheWithoutCrossSessionReuse()
    {
        FakeMattermostServer server(QByteArrayLiteral("avatar-cache"));
        server.separateIdentitiesByToken = true;
        // Avoid a stale disk entry if a previous test run reused this port.
        server.avatarCacheUserId = QUuid::createUuid().toString(QUuid::WithoutBraces).toUtf8();
        QVERIFY(server.listen(QHostAddress::LocalHost));

        AccountManager sessions;
        auto* first = beginFixtureLogin(sessions);
        auto* second = beginFixtureLogin(sessions);
        QVERIFY(!Account::fromBackend(*first));
        QVERIFY(!Account::fromBackend(*second));
        bool firstReady = false;
        bool secondReady = false;
        first->login(credentials(server, QStringLiteral("token-one")),
                    [&](const QString& token) { firstReady = !token.isEmpty(); });
        second->login(credentials(server, QStringLiteral("token-two")),
                     [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        auto* firstAccount = finishFixtureLogin(
            first, QStringLiteral("token-one"), QStringLiteral("First"), {}, false);
        auto* secondAccount = finishFixtureLogin(
            second, QStringLiteral("token-two"), QStringLiteral("Second"), {}, false);
        QVERIFY(firstAccount && secondAccount);
        QVERIFY(activateSimultaneousProfile(
            sessions, QStringList({firstAccount->id(), secondAccount->id()})));
        QCOMPARE(Account::fromBackend(*first), firstAccount);
        QCOMPARE(Account::fromBackend(*second), secondAccount);
        QVERIFY(firstAccount->avatars() && secondAccount->avatars());
        QVERIFY(firstAccount->avatars() != secondAccount->avatars());
        QVERIFY(!firstAccount->avatars()->parent());
        QVERIFY(!secondAccount->avatars()->parent());
        const QJsonObject profile {
            {QStringLiteral("id"), QString::fromUtf8(server.avatarCacheUserId)},
            {QStringLiteral("username"), QStringLiteral("avatar-cache-user")},
            {QStringLiteral("last_picture_update"), 1},
        };
        auto* firstUser = first->getStorage().addUser(profile);
        auto* secondUser = second->getStorage().addUser(profile);
        QVERIFY(firstUser && secondUser);
        auto& firstAvatars = *firstAccount->avatars();
        auto& secondAvatars = *secondAccount->avatars();
        QSignalSpy firstChanged(firstUser, &BackendUser::onAvatarChanged);
        QSignalSpy secondChanged(secondUser, &BackendUser::onAvatarChanged);
        // Same remote ID, but this user belongs to the other Storage.
        firstAvatars.ensureAvatar(*secondUser);
        firstAvatars.ensureAvatar(*firstUser);
        secondAvatars.ensureAvatar(*secondUser);
        QTRY_COMPARE(firstChanged.count(), 1);
        QTRY_COMPARE(secondChanged.count(), 1);
        QCOMPARE(server.avatarCacheRequests, 2);
        QCOMPARE(server.avatarCacheCookies.size(), 2);
        QVERIFY(server.avatarCacheCookies.at(0) != server.avatarCacheCookies.at(1));
        const auto firstDigest = firstUser->avatar.contentDigest();
        const auto secondDigest = secondUser->avatar.contentDigest();
        QVERIFY(firstDigest != secondDigest);
        QCOMPARE(avatarPixmap(firstUser->avatar).toImage().pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(avatarPixmap(secondUser->avatar).toImage().pixelColor(0, 0), QColor(Qt::blue));

        // Remove the resident encoded payloads, not the account disk cache.
        // This simulates eviction; the production eviction policy comes later.
        firstUser->avatar = AvatarData();
        secondUser->avatar = AvatarData();
        firstAvatars.ensureAvatar(*firstUser);
        secondAvatars.ensureAvatar(*secondUser);
        QTRY_COMPARE(firstChanged.count(), 2);
        QTRY_COMPARE(secondChanged.count(), 2);
        QCOMPARE(firstUser->avatar.contentDigest(), firstDigest);
        QCOMPARE(secondUser->avatar.contentDigest(), secondDigest);
        QCOMPARE(firstUser->avatar_picture_update, uint64_t(1));
        QCOMPARE(secondUser->avatar_picture_update, uint64_t(1));
        QCOMPARE(server.avatarCacheRequests, 2);

        QPointer<AvatarService> firstService(firstAccount->avatars());
        QPointer<AvatarService> secondService(secondAccount->avatars());
        firstAccount->storage()->knownUsers.append(QStringLiteral("known-user"));
        firstAccount->storage()->knownActiveUsers.insert(QStringLiteral("known-user"));
        firstAccount->storage()->knownDeletedUsers.insert(QStringLiteral("deleted-user"));
        firstAccount->storage()->knownActiveUsersCount = 1;
        QVERIFY(sessions.requestLogout(*first, true));
        QVERIFY(firstService); // Still alive until the presentation acknowledges.
        sessions.finishSessionRetirement(firstAccount, first);
        QVERIFY(firstService.isNull());
        QVERIFY(!firstAccount->avatars());
        QCOMPARE(secondAccount->avatars(), secondService.data());
        QVERIFY(secondService);
        QTRY_VERIFY(!firstAccount->backend());
        QVERIFY(firstAccount->storage());
        QVERIFY(!firstAccount->storage()->loginUser);
        QVERIFY(firstAccount->storage()->users.empty());
        QVERIFY(firstAccount->storage()->knownUsers.isEmpty());
        QVERIFY(firstAccount->storage()->knownActiveUsers.isEmpty());
        QVERIFY(firstAccount->storage()->knownDeletedUsers.isEmpty());
        QCOMPARE(firstAccount->storage()->knownActiveUsersCount, uint32_t(0));
    }

    void twoUsersOnSameServerHaveSeparateBackendIdentities()
    {
        FakeMattermostServer server(QByteArrayLiteral("shared-server"));
        server.separateIdentitiesByToken = true;
        QVERIFY(server.listen(QHostAddress::LocalHost));

        AccountManager sessions;
        Backend* first = beginFixtureLogin(sessions);
        Backend* second = beginFixtureLogin(sessions);
        bool firstReady = false;
        bool secondReady = false;
        first->login(credentials(server, QStringLiteral("token-one")),
                    [&](const QString& token) { firstReady = !token.isEmpty(); });
        second->login(credentials(server, QStringLiteral("token-two")),
                     [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        Account* firstAccount = finishFixtureLogin(
            first, QStringLiteral("token-one"), QStringLiteral("First"));
        Account* secondAccount = finishFixtureLogin(
            second, QStringLiteral("token-two"), QStringLiteral("Second"));
        QVERIFY(firstAccount);
        QVERIFY(secondAccount);
        QVERIFY(activateSimultaneousProfile(
            sessions, QStringList({firstAccount->id(), secondAccount->id()})));
        QCOMPARE(sessions.registeredBackends().size(), 2);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("shared-server-one")),
                 first);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("shared-server-two")),
                 second);

        QVERIFY(sessions.selectAccount(secondAccount->id()));
        QCOMPARE(sessions.activeBackend(), second);
        QVERIFY(sessions.selectAccount(firstAccount->id()));
        QCOMPARE(sessions.activeBackend(), first);

        // The first account's logout must not drop the second account's
        // authentication, HTTP connection state or registration.
        QPointer<Backend> firstGuard = first;
        QVERIFY(sessions.requestLogout(*first, true));
        sessions.finishSessionRetirement(firstAccount, first);
        QTRY_VERIFY(!firstAccount->backend());
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QVERIFY(sessions.activeBackend() == nullptr);
        QVERIFY(second->loggedIn());
        QVERIFY(!sessions.findAccount(server.origin(),
                                     QStringLiteral("shared-server-one")));
        const auto secondPreferenceRequests = [&server] {
            int count = 0;
            for (const QByteArray& cookie : server.preferenceCookies) {
                if (cookie.contains("MMAUTHTOKEN=token-two"))
                    ++count;
            }
            return count;
        };
        QTRY_COMPARE(secondPreferenceRequests(), 2);
        second->retrieveUserPreferences();
        QTRY_COMPARE(secondPreferenceRequests(), 3);
        // The per-request cookie lists must include both independent tokens,
        // not a single shared last-login token.
        bool sawOne = false;
        bool sawTwo = false;
        for (const QByteArray& cookie : server.preferenceCookies) {
            const bool one = cookie.contains("MMAUTHTOKEN=token-one");
            const bool two = cookie.contains("MMAUTHTOKEN=token-two");
            QVERIFY(one != two);
            sawOne = sawOne || one;
            sawTwo = sawTwo || two;
        }
        // QObject parentage releases only the ended connection.
        QTRY_VERIFY(firstGuard.isNull());
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QVERIFY(sessions.activeBackend() == nullptr);
        QCOMPARE(sessions.registeredBackends().first(), second);
        QVERIFY(second->loggedIn());
        QVERIFY(sawOne && sawTwo);
    }

    void accountFacadeClassifiesTemporaryLoginFailure()
    {
        FakeMattermostServer server(QByteArrayLiteral("migration-user"));
        server.transientIdentityResponses = 1;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* item = manager.createAccount();
        const QPointer<Account> guard(item);
        const QString id = item->id();
        bool completed = false;
        bool accepted = true;
        item->login(credentials(server, QStringLiteral("legacy-token")), {},
                    [&](bool ok, const QString&) { accepted = ok; completed = true; },
                    Account::TokenPersistence::Required);
        QTRY_VERIFY(completed);
        QVERIFY(!accepted);
        QCOMPARE(item->state(), AccountConnectionState::Unavailable);
        QVERIFY(!item->record());
        QVERIFY(manager.empty());
        manager.discardUnconfiguredAccount(item);
        QVERIFY(!manager.account(id));
        QTRY_VERIFY(guard.isNull());
    }

    void accountFacadeRegistersBeforeLogin()
    {
        FakeMattermostServer server(QByteArrayLiteral("facade-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* item = manager.createAccount();
        const QString id = item->id();
        QCOMPARE(manager.account(id), item);
        QVERIFY(!item->backend());
        QVERIFY(!item->record());
        bool accepted = false;
        item->login(credentials(server, QStringLiteral("facade-token")), QStringLiteral("Facade"),
                    [&](bool ok, const QString&) { accepted = ok; });
        QTRY_VERIFY(accepted);
        QCOMPARE(manager.account(id), item);
        QVERIFY(item->record());
        QVERIFY(item->backend());
        QCOMPARE(item->backend()->parent(), static_cast<QObject*>(item));
    }

    void candidateAccountsOwnBackendsThroughQObjectParentage()
    {
        QPointer<Backend> firstGuard;
        QPointer<Backend> secondGuard;
        {
            AccountManager manager;
            Backend* first = beginFixtureLogin(manager);
            Backend* second = beginFixtureLogin(manager);
            firstGuard = first;
            secondGuard = second;
            QPointer<Account> firstOwner(qobject_cast<Account*>(first->parent()));
            QPointer<Account> secondOwner(qobject_cast<Account*>(second->parent()));
            QVERIFY(firstOwner && secondOwner && firstOwner != secondOwner);
            QCOMPARE(firstOwner->parent(), static_cast<QObject*>(&manager));
            QCOMPARE(secondOwner->parent(), static_cast<QObject*>(&manager));
            QCOMPARE(manager.findChildren<Backend*>().size(), 2);
            QSignalSpy destroyed(first, &QObject::destroyed);
            QVERIFY(destroyed.isValid());
            manager.discardCandidate(first);
            // Drain only this candidate's deferred deletion, not unrelated
            // WebSocket reconnect events left over from earlier test cases.
            // The API contract is QObject ownership, not a retrying timer.
            QCoreApplication::sendPostedEvents(first, QEvent::DeferredDelete);
            QVERIFY(firstGuard.isNull());
            QCOMPARE(destroyed.count(), 1);
            QTRY_VERIFY(firstOwner.isNull());
            QVERIFY(secondOwner);
            QVERIFY(secondGuard);
            QCOMPARE(manager.findChildren<Backend*>().size(), 1);
        }
        QVERIFY(secondGuard.isNull());
    }

    void perViewNavigationStateSurvivesProfileSelection()
    {
        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("a"), QStringLiteral("First")},
            {QStringLiteral("b"), QStringLiteral("Second")}
        };
        layout.profiles = {
            {QStringLiteral("profile-a"), QStringLiteral("A"), {QStringLiteral("a")}},
            {QStringLiteral("profile-b"), QStringLiteral("B"), {QStringLiteral("b")}}
        };
        layout.views = {
            {QStringLiteral("view-a"), QStringLiteral("profile-a"),
             QStringLiteral("A"), {QStringLiteral("a")}},
            {QStringLiteral("view-b"), QStringLiteral("profile-b"),
             QStringLiteral("B"), {QStringLiteral("b")}}
        };
        layout.activeViewId = QStringLiteral("view-a");
        QVERIFY(layout.validate());

        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* first = manager.viewSession(QStringLiteral("view-a"));
        auto* second = manager.viewSession(QStringLiteral("view-b"));
        QVERIFY(first);
        QVERIFY(second);
        QVERIFY(first != second);
        QCOMPARE(manager.activeViewTabs(), static_cast<QAbstractItemModel*>(first));

        ViewNavigationSession::Location location;
        location.accountId = QStringLiteral("a");
        location.channelId = QStringLiteral("channel");
        QCOMPARE(first->openTab(location, QStringLiteral("Pinned"), true), 0);
        QSignalSpy firstReset(first, &QAbstractItemModel::modelReset);
        QSignalSpy selected(&manager, &AccountManager::activeViewSessionChanged);

        QVERIFY(manager.activateView(QStringLiteral("view-b")));
        QCOMPARE(manager.activeViewTabs(), static_cast<QAbstractItemModel*>(second));
        QCOMPARE(selected.count(), 1);
        QCOMPARE(second->rowCount(), 0);
        location.accountId = QStringLiteral("b");
        QCOMPARE(second->openTab(location), 0);
        QCOMPARE(second->data(second->index(0, 0),
                              ViewNavigationSession::AccountIdRole).toString(),
                 QStringLiteral("b"));
        QVERIFY(manager.activateView(QStringLiteral("view-a")));
        QCOMPARE(manager.viewSession(QStringLiteral("view-a")), first);
        QCOMPARE(first->rowCount(), 1);
        QCOMPARE(first->data(first->index(0, 0),
                             ViewNavigationSession::PinnedRole).toBool(), true);
        QCOMPARE(firstReset.count(), 0);
        QCOMPARE(selected.count(), 2);
    }

    void profileTransitionsKeepSharedAccountAndWaitForWidgetsTeardown()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("profile-a"));
        FakeMattermostServer sharedServer(QByteArrayLiteral("profile-shared"));
        FakeMattermostServer thirdServer(QByteArrayLiteral("profile-c"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(sharedServer.listen(QHostAddress::LocalHost));
        QVERIFY(thirdServer.listen(QHostAddress::LocalHost));

        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("a"), QStringLiteral("First"),
             firstServer.origin(), QStringLiteral("profile-a"),
             QStringLiteral("first-token")},
            {QStringLiteral("shared"), QStringLiteral("Shared"),
             sharedServer.origin(), QStringLiteral("profile-shared"),
             QStringLiteral("shared-token")},
            {QStringLiteral("c"), QStringLiteral("Third"),
             thirdServer.origin(), QStringLiteral("profile-c"),
             QStringLiteral("third-token")}
        };
        layout.profiles = {
            {QStringLiteral("office"), QStringLiteral("Office"),
             {QStringLiteral("a"), QStringLiteral("shared")}},
            {QStringLiteral("away"), QStringLiteral("Away"),
             {QStringLiteral("shared"), QStringLiteral("c")}}
        };
        layout.views = {
            {QStringLiteral("office-all"), QStringLiteral("office"),
             QStringLiteral("Office all"),
             {QStringLiteral("a"), QStringLiteral("shared")}},
            {QStringLiteral("office-shared"), QStringLiteral("office"),
             QStringLiteral("Shared only"), {QStringLiteral("shared")}},
            {QStringLiteral("away-all"), QStringLiteral("away"),
             QStringLiteral("Away"), {QStringLiteral("shared"), QStringLiteral("c")}}
        };
        layout.activeViewId = QStringLiteral("office-all");
        QVERIFY(layout.validate());

        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        Account* firstAccount = manager.account(QStringLiteral("a"));
        Account* sharedAccount = manager.account(QStringLiteral("shared"));
        Account* thirdAccount = manager.account(QStringLiteral("c"));
        QVERIFY(firstAccount && sharedAccount && thirdAccount);
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("a"));

        Backend* first = beginFixtureLogin(manager, QStringLiteral("a"));
        Backend* shared = beginFixtureLogin(manager, QStringLiteral("shared"));
        bool firstReady = false;
        bool sharedReady = false;
        first->login(credentials(firstServer, QStringLiteral("first-token")),
                     [&](const QString& token) { firstReady = !token.isEmpty(); });
        shared->login(credentials(sharedServer, QStringLiteral("shared-token")),
                      [&](const QString& token) { sharedReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && sharedReady);
        QCOMPARE(finishFixtureLogin(first, QStringLiteral("first-token"),
                                            QStringLiteral("First"), {}, false),
                 firstAccount);
        QCOMPARE(finishFixtureLogin(shared, QStringLiteral("shared-token"),
                                            QStringLiteral("Shared"), {}, false),
                 sharedAccount);

        QSignalSpy activeViewChanges(&manager, &AccountManager::activeViewChanged);
        QSignalSpy modelResets(manager.workspaceTreeModel(),
                              &QAbstractItemModel::modelReset);
        QVector<QPair<Account*, Backend*>> suspensionRequests;
        connect(&manager, &AccountManager::sessionRetirementRequested, this,
                [&](Account* account, Backend* backend) {
            suspensionRequests.append({account, backend});
        });

        // Another view of the same profile changes presentation selection,
        // not account connections. Its hidden first account stays online.
        QVERIFY(manager.activateView(QStringLiteral("office-shared")));
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("shared"));
        QCOMPARE(manager.activeBackend(), shared);
        QCOMPARE(manager.registeredBackends().size(), 2);
        QVERIFY(first->loggedIn());
        QVERIFY(suspensionRequests.isEmpty());
        QCOMPARE(modelResets.count(), 0);
        QVERIFY(manager.activateView(QStringLiteral("office-shared")));
        QCOMPARE(activeViewChanges.count(), 1);

        // The other exclusive profile shares an account. Preserve it and
        // suspend First, but do not start Third until the Widgets are gone.
        QVERIFY(manager.activateView(QStringLiteral("away-all")));
        QCOMPARE(activeViewChanges.count(), 2);
        QCOMPARE(suspensionRequests.size(), 1);
        QCOMPARE(suspensionRequests.first().first, firstAccount);
        QCOMPARE(suspensionRequests.first().second, first);
        QCOMPARE(firstAccount->backend(), first);
        QVERIFY(!first->loggedIn()); // Transports stopped, Storage still owned.
        QCOMPARE(firstServer.logoutRequests, 0); // Suspension is not logout.
        QCOMPARE(thirdAccount->pendingBackend(), static_cast<Backend*>(nullptr));
        QCOMPARE(sharedAccount->backend(), shared);
        QVERIFY(shared->loggedIn());
        QCOMPARE(manager.activeBackend(), shared);

        // A rapid user change before QWidget teardown must supersede the
        // previous desired profile. Never restore Third behind the user.
        QVERIFY(manager.activateView(QStringLiteral("office-all")));
        QCOMPARE(suspensionRequests.size(), 1);
        QCOMPARE(firstAccount->backend(), first);
        QVERIFY(!thirdAccount->pendingBackend());
        manager.finishSessionRetirement(firstAccount, first);
        QVERIFY(!firstAccount->backend());
        QVERIFY(firstAccount->pendingBackend());
        QVERIFY(!thirdAccount->pendingBackend());
        QCOMPARE(sharedAccount->backend(), shared);
        QCOMPARE(modelResets.count(), 0);

        // The reverse switch cancels the pending First restore and starts
        // Third. The one shared authenticated session never changed pointer.
        QVERIFY(manager.activateView(QStringLiteral("away-all")));
        QVERIFY(!firstAccount->pendingBackend());
        QVERIFY(thirdAccount->pendingBackend());
        QCOMPARE(firstServer.logoutRequests, 0);
        QCOMPARE(sharedServer.logoutRequests, 0);
        QCOMPARE(sharedAccount->backend(), shared);
        QVERIFY(shared->loggedIn());
        QCOMPARE(suspensionRequests.size(), 1);
        QCOMPARE(manager.registeredBackends().size(), 1);

        QVERIFY(!manager.activateView(QStringLiteral("no-such-view")));
        QCOMPARE(manager.activeViewId(), QStringLiteral("away-all"));
        QCOMPARE(modelResets.count(), 0);
    }

    void incomingProfileWaitsForEveryOutgoingBackend()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("stop-a"));
        FakeMattermostServer secondServer(QByteArrayLiteral("stop-b"));
        FakeMattermostServer newServer(QByteArrayLiteral("start-c"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));
        QVERIFY(newServer.listen(QHostAddress::LocalHost));

        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("a"), QStringLiteral("First"),
             firstServer.origin(), QStringLiteral("stop-a"),
             QStringLiteral("token-a")},
            {QStringLiteral("b"), QStringLiteral("Second"),
             secondServer.origin(), QStringLiteral("stop-b"),
             QStringLiteral("token-b")},
            {QStringLiteral("c"), QStringLiteral("New"),
             newServer.origin(), QStringLiteral("start-c"),
             QStringLiteral("token-c")}
        };
        layout.profiles = {
            {QStringLiteral("old"), QStringLiteral("Old"),
             {QStringLiteral("a"), QStringLiteral("b")}},
            {QStringLiteral("new"), QStringLiteral("New"),
             {QStringLiteral("c")}}
        };
        layout.views = {
            {QStringLiteral("old-view"), QStringLiteral("old"),
             QStringLiteral("Old view"),
             {QStringLiteral("a"), QStringLiteral("b")}},
            {QStringLiteral("new-view"), QStringLiteral("new"),
             QStringLiteral("New view"), {QStringLiteral("c")}}
        };
        layout.activeViewId = QStringLiteral("old-view");
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        Backend* first = beginFixtureLogin(manager, QStringLiteral("a"));
        Backend* second = beginFixtureLogin(manager, QStringLiteral("b"));
        bool firstReady = false;
        bool secondReady = false;
        first->login(credentials(firstServer, QStringLiteral("token-a")),
                     [&](const QString& token) { firstReady = !token.isEmpty(); });
        second->login(credentials(secondServer, QStringLiteral("token-b")),
                      [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        QCOMPARE(finishFixtureLogin(first, QStringLiteral("token-a"),
                                            QStringLiteral("First"), {}, false),
                 manager.account(QStringLiteral("a")));
        QCOMPARE(finishFixtureLogin(second, QStringLiteral("token-b"),
                                            QStringLiteral("Second"), {}, false),
                 manager.account(QStringLiteral("b")));
        QVector<QPair<Account*, Backend*>> suspensions;
        connect(&manager, &AccountManager::sessionRetirementRequested, this,
                [&](Account* item, Backend* backend) {
            suspensions.append({item, backend});
        });

        QVERIFY(manager.activateView(QStringLiteral("new-view")));
        QCOMPARE(suspensions.size(), 2);
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("c"));
        QVERIFY(!first->loggedIn());
        QVERIFY(!second->loggedIn());
        QVERIFY(!manager.account(QStringLiteral("c"))->pendingBackend());
        // Even an explicit Connect button cannot start the new profile
        // before its old session teardown has finished.
        manager.restoreAccount(QStringLiteral("c"));
        manager.onNetworkChanged();
        QVERIFY(!manager.account(QStringLiteral("c"))->pendingBackend());
        QCOMPARE(firstServer.logoutRequests, 0);
        QCOMPARE(secondServer.logoutRequests, 0);

        manager.finishSessionRetirement(suspensions.first().first,
                                         suspensions.first().second);
        QCOMPARE(suspensions.size(), 2);
        QVERIFY(!manager.account(QStringLiteral("c"))->pendingBackend());

        manager.finishSessionRetirement(suspensions.last().first,
                                         suspensions.last().second);
        QVERIFY(manager.account(QStringLiteral("c"))->pendingBackend());
        QVERIFY(!manager.account(QStringLiteral("a"))->backend());
        QVERIFY(!manager.account(QStringLiteral("b"))->backend());
        QCOMPARE(firstServer.logoutRequests, 0);
        QCOMPARE(secondServer.logoutRequests, 0);

        // The still-pending new login can be cancelled without waiting for
        // wallet/network completion when the user returns to the old profile.
        QVERIFY(manager.activateView(QStringLiteral("old-view")));
        QVERIFY(!manager.account(QStringLiteral("c"))->pendingBackend());
        QVERIFY(manager.account(QStringLiteral("a"))->pendingBackend());
        QVERIFY(manager.account(QStringLiteral("b"))->pendingBackend());
    }

    void profileSwitchWaitsForAnAlreadyRequestedLogout()
    {
        FakeMattermostServer oldServer(QByteArrayLiteral("logout-old"));
        FakeMattermostServer newServer(QByteArrayLiteral("logout-new"));
        QVERIFY(oldServer.listen(QHostAddress::LocalHost));
        QVERIFY(newServer.listen(QHostAddress::LocalHost));

        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("old"), QStringLiteral("Old"), oldServer.origin(),
             QStringLiteral("logout-old"), QStringLiteral("old-login")},
            {QStringLiteral("new"), QStringLiteral("New"), newServer.origin(),
             QStringLiteral("logout-new"), QStringLiteral("new-login")}
        };
        layout.profiles = {
            {QStringLiteral("old-profile"), QStringLiteral("Old"), {QStringLiteral("old")}},
            {QStringLiteral("new-profile"), QStringLiteral("New"), {QStringLiteral("new")}}
        };
        layout.views = {
            {QStringLiteral("old-view"), QStringLiteral("old-profile"), QStringLiteral("Old"),
             {QStringLiteral("old")}},
            {QStringLiteral("new-view"), QStringLiteral("new-profile"), QStringLiteral("New"),
             {QStringLiteral("new")}}
        };
        layout.activeViewId = QStringLiteral("old-view");
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        Backend* backend = beginFixtureLogin(manager, QStringLiteral("old"));
        bool ready = false;
        backend->login(credentials(oldServer, QStringLiteral("old-token")),
                       [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);
        auto* oldAccount = manager.account(QStringLiteral("old"));
        auto* newAccount = manager.account(QStringLiteral("new"));
        QVERIFY(oldAccount && newAccount);
        QCOMPARE(finishFixtureLogin(backend, QStringLiteral("old-login"),
                                            QStringLiteral("Old"), {}, false), oldAccount);
        QSignalSpy requests(&manager, &AccountManager::sessionRetirementRequested);
        QSignalSpy newState(newAccount, &Account::stateChanged);
        QVERIFY(manager.requestLogout(*backend));
        QVERIFY(manager.isRetiring(backend));
        QCOMPARE(requests.count(), 1);
        QVERIFY(!manager.requestLogout(*backend));
        QVERIFY(manager.activateView(QStringLiteral("new-view")));
        QCOMPARE(requests.count(), 1);
        QVERIFY(!newAccount->pendingBackend());
        manager.restoreAccount(newAccount->id());
        QCOMPARE(newState.count(), 0);
        QCOMPARE(oldServer.logoutRequests, 0);
        QCOMPARE(oldAccount->backend(), backend);
        QVERIFY(backend->getStorage().loginUser);

        manager.finishSessionRetirement(oldAccount, backend);
        manager.finishSessionRetirement(oldAccount, backend);
        QTRY_VERIFY(!oldAccount->backend());
        QCOMPARE(oldServer.logoutRequests, 1);
        QVERIFY(!manager.hasRetiringSessions());
        QVERIFY(newState.count() > 0);
    }

    void activeProfileRestoresHiddenAccountsButNotOtherProfiles()
    {
        WorkspaceLayout layout;
        layout.accounts = {
            {QStringLiteral("one"), QStringLiteral("One"),
             QStringLiteral("https://one.example.org"), QStringLiteral("user-one"),
             QStringLiteral("login-one")},
            {QStringLiteral("hidden"), QStringLiteral("Hidden"),
             QStringLiteral("https://hidden.example.org"), QStringLiteral("user-hidden"),
             QStringLiteral("login-hidden")},
            {QStringLiteral("other"), QStringLiteral("Other"),
             QStringLiteral("https://other.example.org"), QStringLiteral("user-other"),
             QStringLiteral("login-other")}
        };
        layout.profiles = {
            {QStringLiteral("first"), QStringLiteral("First"),
             {QStringLiteral("one"), QStringLiteral("hidden")}},
            {QStringLiteral("second"), QStringLiteral("Second"),
             {QStringLiteral("other")}}
        };
        layout.views = {
            {QStringLiteral("shown"), QStringLiteral("first"),
             QStringLiteral("Shown"), {QStringLiteral("one")}},
            {QStringLiteral("hidden-view"), QStringLiteral("first"),
             QStringLiteral("Hidden view"), {QStringLiteral("hidden")}},
            {QStringLiteral("other-view"), QStringLiteral("second"),
             QStringLiteral("Other view"), {QStringLiteral("other")}}
        };
        layout.activeViewId = QStringLiteral("shown");
        QVERIFY(layout.validate());
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));

        // "Connect" for an account outside the active profile must not
        // silently violate profile exclusivity.
        manager.restoreAccount(QStringLiteral("other"));
        QVERIFY(!manager.account(QStringLiteral("other"))->pendingBackend());

        manager.restoreActiveProfile();
        QVERIFY(manager.account(QStringLiteral("one"))->pendingBackend());
        QVERIFY(manager.account(QStringLiteral("hidden"))->pendingBackend());
        QVERIFY(!manager.account(QStringLiteral("other"))->pendingBackend());

        QVERIFY(manager.activateView(QStringLiteral("hidden-view")));
        QVERIFY(manager.account(QStringLiteral("one"))->pendingBackend());
        QVERIFY(manager.account(QStringLiteral("hidden"))->pendingBackend());
        QVERIFY(!manager.account(QStringLiteral("other"))->pendingBackend());

        QVERIFY(manager.activateView(QStringLiteral("other-view")));
        QVERIFY(!manager.account(QStringLiteral("one"))->pendingBackend());
        QVERIFY(!manager.account(QStringLiteral("hidden"))->pendingBackend());
        QVERIFY(manager.account(QStringLiteral("other"))->pendingBackend());
        QCOMPARE(manager.selectedAccountId(), QStringLiteral("other"));
    }

    void accountEditPreservesIdentityAndDiscardsOnlyCandidates()
    {
        WorkspaceLayout layout;
        const QString id = layout.upsertAuthenticatedAccount(
            QStringLiteral("https://account.example.test/"),
            QStringLiteral("remote-user"), QStringLiteral("saved-login"),
            QStringLiteral("Original name"));
        QVERIFY(!id.isEmpty());
        AccountManager sessions;
        QVERIFY(sessions.load(layout.toJson()));
        QVERIFY(!sessions.beginAccountEdit(QStringLiteral("missing")));
        const auto edit = sessions.beginAccountEdit(id);
        QVERIFY(edit);
        QCOMPARE(edit->server, layout.account(id)->serverBaseUrl);
        QCOMPARE(edit->login, QStringLiteral("saved-login"));
        QCOMPARE(edit->displayName, QStringLiteral("Original name"));
        QCOMPARE(edit->serverUserId, QStringLiteral("remote-user"));
        QVERIFY(!edit->connected);
        QCOMPARE(sessions.account(id)->state(), AccountConnectionState::Connecting);
        QPointer<Backend> candidate(edit->candidate);
        QVERIFY(candidate);
        auto* candidateOwner = qobject_cast<Account*>(candidate->parent());
        QVERIFY(candidateOwner);
        QCOMPARE(candidateOwner, sessions.account(id));
        QCOMPARE(candidateOwner->parent(), static_cast<QObject*>(&sessions));

        const auto renamed = sessions.finishAccountEdit(
            id, candidate.data(), false, {}, QStringLiteral("Renamed"));
        QVERIFY(renamed.status == AccountManager::AccountEditStatus::MetadataOnly);
        QCOMPARE(renamed.accountId, id);
        QCOMPARE(sessions.layout().account(id)->name, QStringLiteral("Renamed"));
        QCOMPARE(sessions.layout().account(id)->serverUserId, QStringLiteral("remote-user"));
        QCOMPARE(sessions.layout().account(id)->loginName, QStringLiteral("saved-login"));
        QVERIFY(!sessions.activeBackend());

        const auto rejected = sessions.finishAccountEdit(
            id, candidate.data(), true, QStringLiteral("other"), QStringLiteral("Wrong"));
        QVERIFY(rejected.status == AccountManager::AccountEditStatus::Rejected);
        QCOMPARE(sessions.layout().account(id)->name, QStringLiteral("Renamed"));
        sessions.discardCandidate(candidate.data());
        QTRY_VERIFY(candidate.isNull());
        QCOMPARE(sessions.allAccounts().size(), 1);
    }

    void duplicateSessionRegistrationCannotReplaceAnExistingAccount()
    {
        FakeMattermostServer server(QByteArrayLiteral("same-user"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager sessions;
        Backend* first = beginFixtureLogin(sessions);
        Backend* duplicate = beginFixtureLogin(sessions);
        bool firstReady = false;
        bool secondReady = false;
        first->login(credentials(server, QStringLiteral("one-token")),
                     [&](const QString& token) { firstReady = !token.isEmpty(); });
        duplicate->login(credentials(server, QStringLiteral("two-token")),
                         [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);

        Account* persistent = finishFixtureLogin(
            first, QStringLiteral("first"), QStringLiteral("Office"));
        QVERIFY(persistent);
        const QString id = persistent->id();
        QVERIFY(!finishFixtureLogin(
            duplicate, QStringLiteral("second"), QStringLiteral("Office")));
        const auto duplicateEdit = sessions.finishAccountEdit(
            id, duplicate, true, QStringLiteral("second"), QStringLiteral("Other name"));
        QVERIFY(duplicateEdit.status == AccountManager::AccountEditStatus::AlreadyConnected);
        QCOMPARE(duplicateEdit.accountId, id);
        QCOMPARE(sessions.layout().account(id)->name, QStringLiteral("Office"));
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QCOMPARE(sessions.activeBackend(), first);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("same-user")),
                 first);

        // A new Backend may reuse the exact same persistent account ID.
        QPointer<Backend> firstGuard = first;
        QVERIFY(sessions.requestLogout(*first, true));
        sessions.finishSessionRetirement(persistent, first);
        QTRY_VERIFY(!persistent->backend());
        QTRY_VERIFY(firstGuard.isNull());
        QVERIFY(sessions.activeBackend() == nullptr);

        QPointer<Account> duplicateOwner(qobject_cast<Account*>(duplicate->parent()));
        QVERIFY(duplicateOwner && duplicateOwner != persistent);
        // A duplicate can never be adopted, even after the old session stops.
        QVERIFY(!finishFixtureLogin(duplicate, QStringLiteral("second"),
                                              QStringLiteral("Office")));
        sessions.discardCandidate(duplicate);
        QTRY_VERIFY(duplicateOwner.isNull());
        duplicate = beginFixtureLogin(sessions, id);
        QVERIFY(duplicate);
        bool recovered = false;
        duplicate->login(credentials(server, QStringLiteral("two-token")),
                         [&](const QString& token) { recovered = !token.isEmpty(); });
        QTRY_VERIFY(recovered);
        const auto recovery = sessions.finishAccountEdit(
            id, duplicate, true, QStringLiteral("second"), QStringLiteral("Recovered"));
        QVERIFY(recovery.status == AccountManager::AccountEditStatus::Authenticated);
        QCOMPARE(recovery.accountId, id);
        QCOMPARE(sessions.account(id), persistent);
        QCOMPARE(sessions.layout().account(id)->name, QStringLiteral("Recovered"));
        // Closing the credential editor must not destroy its adopted Backend.
        sessions.discardCandidate(duplicate);
        QCOMPARE(persistent->backend(), duplicate);
        QCOMPARE(duplicate->parent(), static_cast<QObject*>(persistent));
        QCOMPARE(persistent->id(), id);
        QCOMPARE(sessions.activeBackend(), duplicate);
        QCOMPARE(sessions.registeredBackends().size(), 1);
        QCOMPARE(sessions.findAccount(server.origin(), QStringLiteral("same-user")),
                 duplicate);
        QCOMPARE(sessions.allAccounts().size(), 1);

        QPointer<Backend> duplicateGuard = duplicate;
        QVERIFY(sessions.requestLogout(*duplicate, true));
        sessions.finishSessionRetirement(persistent, duplicate);
        QTRY_VERIFY(!persistent->backend());
        QTRY_VERIFY(duplicateGuard.isNull());
        QCOMPARE(sessions.registeredBackends().size(), 0);
        QCOMPARE(sessions.allAccounts().size(), 1);
    }

    void savedAttachmentPathsDoNotSurviveAccountSwitch()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("old-account"));
        FakeMattermostServer secondServer(QByteArrayLiteral("new-account"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));

        Backend backend;
        bool firstReady = false;
        backend.login(credentials(firstServer, QStringLiteral("old-token")),
                      [&](const QString& token) { firstReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady);

        QTemporaryDir local;
        QVERIFY(local.isValid());
        const QString savedPath = local.filePath(QStringLiteral("saved.bin"));
        QFile saved(savedPath);
        QVERIFY(saved.open(QIODevice::WriteOnly));
        QCOMPARE(saved.write(QByteArrayLiteral("old-account-private-bytes")),
                 qint64(QByteArrayLiteral("old-account-private-bytes").size()));
        saved.close();

        AttachmentService& attachments = AttachmentService::instance(backend);
        attachments.rememberLocalFile(QStringLiteral("shared-file"), savedPath);
        QCOMPARE(attachments.localFilePath(QStringLiteral("shared-file")),
                 savedPath);

        backend.reset();
        QVERIFY(attachments.localFilePath(QStringLiteral("shared-file")).isEmpty());

        bool secondReady = false;
        backend.login(credentials(secondServer, QStringLiteral("new-token")),
                      [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(secondReady);
        // Backend remains the same QObject across both authenticated sessions;
        // a new server must not inherit previously saved local file paths.
        QVERIFY(attachments.localFilePath(QStringLiteral("shared-file")).isEmpty());
        QByteArray secondData;
        backend.retrieveFile(QStringLiteral("shared-file"),
                             [&](const QByteArray& data) { secondData = data; });
        QTRY_COMPARE(secondData, QByteArrayLiteral("bytes-new-account"));
        QCOMPARE(firstServer.fileRequests, 0);
        QCOMPARE(secondServer.fileRequests, 1);
        checkCookies(secondServer.fileCookies,
                     "new-token", "old-token");
    }

    void unauthorizedEndpointValidatesOnlyItsOwnAccount()
    {
        FakeMattermostServer firstServer(QByteArrayLiteral("first-user"));
        FakeMattermostServer secondServer(QByteArrayLiteral("second-user"));
        QVERIFY(firstServer.listen(QHostAddress::LocalHost));
        QVERIFY(secondServer.listen(QHostAddress::LocalHost));

        Backend first;
        Backend second;
        bool firstReady = false;
        bool secondReady = false;
        first.login(credentials(firstServer, QStringLiteral("first-token")),
                    [&](const QString& token) { firstReady = !token.isEmpty(); });
        second.login(credentials(secondServer, QStringLiteral("second-token")),
                     [&](const QString& token) { secondReady = !token.isEmpty(); });
        QTRY_VERIFY(firstReady && secondReady);
        QSignalSpy firstExpired(&first, &Backend::authenticationExpired);
        QSignalSpy secondExpired(&second, &Backend::authenticationExpired);
        QVERIFY(firstExpired.isValid());
        QVERIFY(secondExpired.isValid());

        // An endpoint-specific 401 alone is insufficient to invalidate the
        // session if /users/me still accepts this account's token.
        firstServer.rejectPreferences = true;
        first.retrieveUserPreferences();
        QTRY_COMPARE(firstServer.identityRequests, 2);
        QCOMPARE(firstExpired.count(), 0);
        QVERIFY(first.loggedIn());
        QVERIFY(second.loggedIn());

        // The same server subsequently rejects /users/me as well. Emit just
        // one account-local expiration notification; do not kill the process.
        firstServer.rejectIdentity = true;
        first.retrieveUserPreferences();
        QTRY_COMPARE(firstExpired.count(), 1);
        QCOMPARE(secondExpired.count(), 0);
        QVERIFY(second.loggedIn());
        const int previousSecondPreferences = secondServer.preferencesRequests;
        second.retrieveUserPreferences();
        QTRY_VERIFY(secondServer.preferencesRequests > previousSecondPreferences);
        checkCookies(secondServer.preferenceCookies,
                     "second-token", "first-token");

        // Further simultaneous errors must not create multiple logout flows.
        first.retrieveUserPreferences();
        QTRY_VERIFY(firstServer.preferencesRequests >= 4);
        QCOMPARE(firstExpired.count(), 1);
    }

    void cancellationOfOneLoginDoesNotCancelTheOther()
    {
        FakeMattermostServer stalled(QByteArrayLiteral("stalled-user"));
        FakeMattermostServer healthy(QByteArrayLiteral("healthy-user"));
        stalled.holdIdentity = true;
        QVERIFY(stalled.listen(QHostAddress::LocalHost));
        QVERIFY(healthy.listen(QHostAddress::LocalHost));
        AccountManager sessions;
        Backend* waitingBackend = beginFixtureLogin(sessions);
        Backend* activeBackend = beginFixtureLogin(sessions);

        bool staleCallback = false;
        waitingBackend->login(credentials(stalled, QStringLiteral("stalled-token")),
                             [&](const QString&) { staleCallback = true; });

        QString activeToken;
        bool activeComplete = false;
        activeBackend->login(credentials(healthy, QStringLiteral("active-token")),
                            [&](const QString& token) {
                                activeToken = token;
                                activeComplete = true;
                            });
        QTRY_COMPARE(stalled.identityRequests, 1);
        waitingBackend->cancelPendingLogin();
        QTRY_VERIFY(activeComplete);
        QCOMPARE(activeToken, QStringLiteral("active-token"));
        QVERIFY(!staleCallback);
        QVERIFY(!waitingBackend->loggedIn());
        QVERIFY(activeBackend->loggedIn());
        QVERIFY(!finishFixtureLogin(
            waitingBackend, QStringLiteral("stalled"), QStringLiteral("Stalled")));
        Account* active = finishFixtureLogin(
            activeBackend, QStringLiteral("healthy"), QStringLiteral("Healthy"));
        QVERIFY(active);
        QCOMPARE(sessions.activeBackend(), activeBackend);
        QPointer<Backend> waitingGuard(waitingBackend);
        sessions.discardCandidate(waitingBackend);
        QTRY_VERIFY(waitingGuard.isNull());
        QCOMPARE(sessions.registeredBackends().size(), 1);

        QTRY_COMPARE(healthy.preferencesRequests, 2);
        activeBackend->retrieveUserPreferences();
        QTRY_COMPARE(healthy.preferencesRequests, 3);
        checkCookies(healthy.preferenceCookies, "active-token", "stalled-token");
    }
    void sidebarWidthSurvivesPermanentWindowRestartAndHiddenShutdown()
    {
        const QString key = QStringLiteral("sidebar_splitter_state");
        auto* options = MLOptions::instance();
        struct RestoreOption {
            MLOptions* options;
            QString key;
            QByteArray original;
            ~RestoreOption() { options->setValue(key, original); }
        } restore {options, key, options->value<QByteArray>(key)};

        QSplitter previous(Qt::Horizontal);
        previous.addWidget(new QWidget);
        previous.addWidget(new QWidget);
        previous.resize(1100, 720);
        previous.setSizes({400, 699});
        options->setValue(key, previous.saveState());

        QSystemTrayIcon tray;
        QByteArray saved;
        int savedWidth = 0;
        {
            MainWindow window(nullptr, tray);
            window.resize(1100, 720);
            window.show();
            auto* sidebar = window.findChild<QSplitter*>(QStringLiteral("sidebarSplitter"));
            QVERIFY(sidebar);
            QTRY_VERIFY(sidebar->width() > 800);
            QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - 400) <= 35);
            sidebar->setSizes({340, sidebar->sizes().at(0) + sidebar->sizes().at(1) - 340});
            QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - 340) <= 35);
            savedWidth = sidebar->sizes().at(0);
            window.saveState();
            saved = options->value<QByteArray>(key);
            QVERIFY(!saved.isEmpty());
            window.hide();
            window.saveState();
            QCOMPARE(options->value<QByteArray>(key), saved);
        }

        MainWindow restarted(nullptr, tray);
        restarted.resize(1100, 720);
        restarted.show();
        auto* sidebar = restarted.findChild<QSplitter*>(QStringLiteral("sidebarSplitter"));
        QVERIFY(sidebar);
        QTRY_VERIFY(sidebar->width() > 800);
        QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - savedWidth) <= 35);
        restarted.resize(1250, 720);
        QTRY_VERIFY(qAbs(sidebar->sizes().at(0) - savedWidth) <= 35);
    }

    void navigationControllerStopsObservingAreasBeforeWindowDestruction()
    {
        // Regression: during MainWindow's QObject child teardown, a ChatArea
        // emits destroyed after its QStackedWidget has been deleted. The old
        // navigation controller immediately synchronized using that dead widget.
        FakeMattermostServer server(QByteArrayLiteral("exit-account"));
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Account account(QStringLiteral("exit-account-local"), nullptr);
        Backend backend(&account);
        bool ready = false;
        backend.login(credentials(server, QStringLiteral("saved-token")),
                      [&](const QString& token) { ready = !token.isEmpty(); });
        QTRY_VERIFY(ready);

        QSystemTrayIcon tray;
        ViewNavigationSession view(QStringLiteral("exit-view"));
        view.setAllowedAccounts({account.id()});
        auto* window = new MainWindow(nullptr, tray);
        window->setVisibleAccounts({account.id()}, {}, QStringLiteral("recent"));
        window->bindViewNavigation(&view);
        backend.startAccountData();
        QVERIFY(window->attachNavigationBackend(backend));
        window->selectPresentationBackend(&backend);
        auto& navigation = NavigationUiController::instance(*window);

        auto* threads = window->findChild<QStackedWidget*>(
            QStringLiteral("threadStack"));
        QVERIFY(threads);
        // Model a tracked conversation whose destroyed signal is delivered
        // synchronously during the recursive destruction of Qt Widgets.
        auto* conversation = new QWidget;
        threads->addWidget(conversation);
        QPointer<QWidget> conversationGuard(conversation);
        QPointer<NavigationUiController> navigationGuard(&navigation);
        connect(conversation, &QObject::destroyed, &navigation,
                [&navigation] { navigation.saveSession(); });
        delete window;
        QVERIFY(conversationGuard.isNull());
        QVERIFY(navigationGuard.isNull());
    }
};

QTEST_MAIN(BackendMultiServerLoginTest)
#include "BackendMultiServerLoginTest.moc"
