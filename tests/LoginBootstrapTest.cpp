#include <QtTest>
#include <future>
#include <QStackedWidget>
#include <QComboBox>
#include "ui/FirstRun.h"
#include "mainwindow.h"
#include <QSystemTrayIcon>
#include "ui/WorkProfileEditor.h"
#include "backend/DirectoryPolicy.h"
#include <QPlainTextEdit>

#include <QApplication>
#include <QJsonDocument>
#include <QCheckBox>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QSysInfo>
#include <QCryptographicHash>

#include "backend/Backend.h"
#include "backend/LocalMessageCrypto.h"
#include "login/LoginDialog.h"
#include "login/DesktopSso.h"
#include "backend/LoginHintProbe.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "migrations/MigrationManager.h"
#include "backend/LoginResponsePolicy.h"
#include "backend/SessionTokenStore.h"
#include "backend/Storage.h"
#include "backend/types/BackendLoginData.h"
#include "options/MLOptions.h"

using namespace Mattermost;

class LoginHttpServer final : public QTcpServer
{
public:
    bool offline = true;
    bool holdResponses = false;
    int identityRequests = 0;
    int callsRequests = 0;
    QByteArray callsStatus;
    QByteArray callsBody;

    LoginHttpServer()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                QTcpSocket* socket = nextPendingConnection();
                connect(socket, &QTcpSocket::disconnected,
                        socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    QByteArray bytes = socket->property("received").toByteArray()
                        + socket->readAll();
                    socket->setProperty("received", bytes);
                    if (!bytes.contains("\r\n\r\n") ||
                        socket->property("responded").toBool()) return;
                    socket->setProperty("responded", true);
                    // The successful login also requests preferences and
                    // may initiate other API calls. Count only the identity
                    // request that this test intends to verify.
                    if (bytes.startsWith("GET /api/v4/users/me HTTP/")) {
                        ++identityRequests;
                    }
                    if (holdResponses) return;

                    const bool config = bytes.startsWith("GET /plugins/com.mattermost.calls/config HTTP/");
                    if (config) ++callsRequests;
                    const QByteArray body = config ? callsBody : offline
                        ? QByteArrayLiteral("{}")
                        : QByteArrayLiteral(
                            "{\"id\":\"user-id\",\"username\":\"test-user\"}");
                    const QByteArray status = config ? callsStatus : offline
                        ? QByteArrayLiteral("503 Service Unavailable")
                        : QByteArrayLiteral("200 OK");
                    const QByteArray tokenHeader = bytes.startsWith("POST /api/v4/users/login HTTP/") && !offline
                        ? QByteArrayLiteral("Token: issued-token\r\n") : QByteArray();
                    socket->write("HTTP/1.1 " + status + "\r\n" + tokenHeader
                        + "Content-Type: application/json\r\n"
                          "Connection: close\r\nContent-Length: "
                        + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

class LoginBootstrapTest final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        // The native Windows settings backend requires a concrete
        // application/organization identity. Mirror the real application's
        // initialization and keep tests separate from user settings.
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("login-bootstrap-test"));
        QStandardPaths::setTestModeEnabled(true);
    }

    void browserSsoPreservesPasswordChoices()
    {
        QJsonObject config{{"EnableSaml", "true"}, {"EnableLdap", "false"},
                           {"EnableSignInWithEmail", false}, {"EnableSignInWithUsername", "false"}};
        QVERIFY(BrowserSso::autoStart(config, BrowserSso::providers(config)));
        auto multiple = config;
        multiple.insert("EnableSignUpWithOpenId", true);
        QVERIFY(!BrowserSso::autoStart(multiple, BrowserSso::providers(multiple)));
        QCOMPARE(BrowserSso::providerName(BrowserSso::providers(multiple).last()), QStringLiteral("OpenID Connect"));
        for (const auto* key : {"EnableLdap", "EnableSignInWithLDAP", "EnableSignInWithEmail", "EnableSignInWithUsername"}) {
            auto mixed = config;
            mixed.insert(QLatin1String(key), "true");
            QVERIFY(!BrowserSso::autoStart(mixed, BrowserSso::providers(mixed)));
            QCOMPARE(DesktopSso::providers(mixed), QStringList{QStringLiteral("/login/sso/saml")});
        }
        config.insert("EnableLdap", true);
        QVERIFY(LoginHintProbe::passwordMethods(config).available());
    }

    void browserSsoRejectsUnrelatedBrowserReplies()
    {
        const auto base = DesktopSso::baseUrl("https://chat.example.invalid/team/");
        QCOMPARE(base.path(), QStringLiteral("/team"));
        QVERIFY(DesktopSso::baseUrl("http://chat.example.invalid").isEmpty());
        QVERIFY(DesktopSso::baseUrl("https://user@chat.example.invalid").isEmpty());
        QVERIFY(DesktopSso::baseUrl("https://chat.example.invalid/?next=a").isEmpty());
        QCOMPARE(DesktopSso::providers({{"EnableSaml", "true"}, {"EnableSignUpWithOpenId", false}}),
                 QStringList{QStringLiteral("/login/sso/saml")});
        QCOMPARE(DesktopSso::providers({{"EnableSaml", true}, {"EnableSignUpWithOpenId", "true"}}).size(), 2);
        QVERIFY(DesktopSso::providers({{"EnableLdap", "true"}}).isEmpty());
        BrowserSso attempt(nullptr);
        const auto start = attempt.begin(base, "/oauth/openid/login", [](BackendLoginData) {});
        QCOMPARE(start.path(), QStringLiteral("/team/oauth/openid/login"));
        const auto state = QUrlQuery(start).queryItemValue("desktop_token");
        QCOMPARE(state.size(), 64);
        const auto suffix = "/login/desktop?client_token=" + state + "&server_token=sample";
        const auto link = "mattermost://chat.example.invalid/team" + suffix;
        QCOMPARE(DesktopSso::code(base, state, QUrl(link)), QStringLiteral("sample"));
        QVERIFY(DesktopSso::code(base, "stale", QUrl(link)).isEmpty());
        QVERIFY(!attempt.receive(QUrl("mattermost://other.example.invalid/team" + suffix)));
        QVERIFY(!attempt.receive(QUrl("mattermost://chat.example.invalid" + suffix)));
        QVERIFY(!attempt.receive(QUrl(link + "&server_token=other")));
        QVERIFY(!attempt.receive(QUrl(link + "&client_token=other")));
        QVERIFY(attempt.awaitingReturn());
        attempt.stop();
        QVERIFY(!attempt.awaitingReturn());
        QVERIFY(!attempt.receive(QUrl(link)));
        const auto retry = attempt.begin(base, "/oauth/openid/login", [](BackendLoginData) {});
        QVERIFY(QUrlQuery(retry).queryItemValue("desktop_token") != state);
        QVERIFY(!attempt.receive(QUrl(link)));
        QVERIFY(attempt.awaitingReturn());
    }

    void desktopSsoRoutesOnlyToPendingAttempt()
    {
        QTcpServer target;
        QVERIFY(target.listen(QHostAddress::LocalHost));
        DesktopSso attempt(nullptr);
        const QUrl base(QStringLiteral("https://127.0.0.1:%1").arg(target.serverPort()));
        const auto start = attempt.begin(base, "/login/sso/saml", [](BackendLoginData) {});
        const auto state = QUrlQuery(start).queryItemValue("desktop_token");
        const auto link = "mattermost://" + base.authority() + "/login/desktop?client_token="
            + state + "&server_token=sample";
        // The browser handler runs independently of the receiving event loop.
        auto sender = std::async(std::launch::async, [link] { return DesktopSso::forward(link); });
        QTRY_VERIFY(target.hasPendingConnections());
        QVERIFY(sender.get());
        QVERIFY(!attempt.receive(QUrl(link)));
        attempt.stop();
    }

    void firstLoginSaveWithoutSignIn()
    {
        QStackedWidget stack;
        AccountManager manager;
        showFirstRun(stack, manager);
        QVERIFY(isFirstRunActive(stack));
        auto* login = stack.findChild<LoginDialog*>();
        QVERIFY(login);
        LoginHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        login->findChild<QLineEdit*>("domain_lineEdit")->setText(
            QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        login->findChild<QLineEdit*>("username_lineEdit")->setText("user-a");
        login->findChild<QLineEdit*>("password_lineEdit")->setText("sample-secret");
        login->findChild<QPushButton*>("saveWithoutLogin")->click();
        QVERIFY(!isFirstRunActive(stack));
        QCOMPARE(stack.count(), 0);
        QCOMPARE(manager.allAccounts().size(), 1);
        auto* item = manager.allAccounts().first();
        QVERIFY(item->record()->isConfigured());
        QVERIFY(!item->record()->hasConnectionIdentity());
        QVERIFY(!item->loginInProgress());
        QVERIFY(!item->backend());
        QVERIFY(!manager.layout().toJson().contains("sample-secret"));
    }

    void firstLoginStaysInChatUntilConnected_data()
    {
        QTest::addColumn<bool>("navigate");
        QTest::newRow("finish") << false;
        QTest::newRow("open-chat") << true;
    }

    void firstLoginStaysInChatUntilConnected()
    {
        QFETCH(bool, navigate);
        SessionTokenStore::useInMemoryBackendForTests(true);
        LoginHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        QSystemTrayIcon tray;
        MainWindow window(nullptr, tray);
        window.installServersSidebar(manager);
        window.resize(1100, 800);
        window.show();
        window.showFirstLogin(manager);
        window.showFirstLogin(manager);
        auto* chatStack = window.findChild<QStackedWidget*>("chatAreaStackedWidget");
        QVERIFY(chatStack);
        auto& stack = *chatStack;
        QCOMPARE(stack.count(), 1);
        auto* login = stack.findChild<LoginDialog*>();
        QVERIFY(login);
        QTRY_VERIFY(login->isVisible());
        QVERIFY(!login->isWindow());
        QVERIFY(login->width() < stack.width());
        QVERIFY(login->findChild<QPushButton*>("cancel_pushButton")->isHidden());
        login->reject();
        QVERIFY(login->isVisible());
        auto* url = login->findChild<QLineEdit*>("domain_lineEdit");
        url->setText(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        login->findChild<QLineEdit*>("username_lineEdit")->setText(QStringLiteral("test-user"));
        auto* password = login->findChild<QLineEdit*>("password_lineEdit");
        password->setText(QStringLiteral("test-password"));
        auto* submit = login->findChild<QPushButton*>("login_pushButton");
        submit->click();
        QVERIFY(!submit->isEnabled());
        QCOMPARE(manager.allAccounts().size(), 1);
        auto* pending = manager.allAccounts().first();
        QVERIFY(pending->record()->isConfigured());
        QVERIFY(!pending->backend());
        QTRY_VERIFY(submit->isEnabled());
        QCOMPARE(login->editingAccount(), pending);
        QVERIFY(!pending->record()->hasConnectionIdentity());
        QVERIFY(!pending->lastLoginFailure().summary.isEmpty());
        QCOMPARE(login->findChild<QLabel*>("error_label")->text(), pending->lastLoginFailure().summary);
        const auto serverIndex = manager.workspaceTreeModel()->index(0, 0);
        QVERIFY(serverIndex.data(Qt::ToolTipRole).toString().contains(pending->lastLoginFailure().summary));
        QVERIFY(!manager.layout().toJson().contains(password->text().toUtf8()));
        QVERIFY(login->isVisible());
        QCOMPARE(password->text(), QStringLiteral("test-password"));
        server.offline = false;
        submit->click();
        QTRY_VERIFY(stack.findChild<QWidget*>("chatPreview"));
        QCOMPARE(manager.allAccounts().size(), 1);
        QCOMPARE(manager.allAccounts().first(), pending);
        QVERIFY(pending->record()->hasConnectionIdentity());
        auto* preview = stack.findChild<QWidget*>("chatPreview");
        QVERIFY(manager.activeViewTabs());
        QVERIFY(stack.currentWidget() && stack.currentWidget()->isAncestorOf(preview));
        QVERIFY(preview->isVisible());
        auto* scheme = stack.findChild<QComboBox*>("firstColorScheme");
        QVERIFY(scheme && scheme->isVisible());
        if (navigate) {
            auto* chat = new QWidget;
            stack.addWidget(chat);
            stack.setCurrentWidget(chat);
            QCOMPARE(stack.currentWidget(), chat);
            QCOMPARE(stack.count(), 1);
            QTRY_VERIFY(!stack.findChild<QWidget*>("chatPreview"));
            return;
        }
        auto* theme = stack.findChild<QComboBox*>("firstChatTheme");
        QVERIFY(theme);
        for (const auto& id : {QStringLiteral("twilight"), QStringLiteral("light")}) {
            const int index = scheme->findData(id);
            QVERIFY(index >= 0);
            scheme->setCurrentIndex(index);
            for (int style : {1, 0}) {
                theme->setCurrentIndex(style);
                const auto rows = preview->findChildren<QLabel*>();
                QCOMPARE(rows.size(), 2);
                for (auto* row : rows) {
                    row->ensurePolished();
                    QCOMPARE(row->palette().color(row->foregroundRole()), preview->palette().color(QPalette::Text));
                    if (style == 1) {
                        // Light has a white incoming bubble on a white canvas.
                        // Its top edge must still be visible.
                        const auto image = row->grab().toImage();
                        QVERIFY(!image.isNull());
                        QVERIFY(image.pixelColor(image.width() / 2, 0) != preview->palette().color(QPalette::Base));
                    } else {
                        QVERIFY(row->contentsMargins().isNull());
                    }
                }
            }
        }
        scheme->setCurrentIndex(0);
        auto* next = stack.findChild<QPushButton*>("firstNext");
        next->click();
        auto* mirrors = stack.findChild<QPlainTextEdit*>("firstMirrors");
        QVERIFY(mirrors->isVisible());
#ifdef MATTERLEAST_HAS_DIRECTORY
        auto* account = manager.allAccounts().first();
        auto* service = ActiveDirectory::forSession(account->backend());
        QVERIFY(service);
        // Exercise the shared editor without a live domain or an installed module.
        WorkProfileEditor editor(*account, *service, nullptr);
        auto* source = editor.findChild<QComboBox*>("workNameSource");
        auto* format = editor.findChild<QComboBox*>("workNameFormat");
        auto* sample = editor.findChild<QLabel*>("workNamePreview");
        QVERIFY(source && format && sample);
        const int previous = service->nameFormat();
        QCOMPARE(previous, int(DirectoryPolicy::GivenFirst));
        source->setCurrentIndex(source->findData(int(DirectoryPolicy::Display)));
        QVERIFY(!format->isEnabled());
        source->setCurrentIndex(source->findData(int(DirectoryPolicy::Automatic)));
        QVERIFY(format->isEnabled());
        format->setCurrentIndex(DirectoryPolicy::Initials);
        QVERIFY(sample->text().contains(QStringLiteral("Фамилия И. О.")));
        QCOMPARE(service->nameFormat(), previous);
        editor.save();
        QCOMPARE(service->nameFormat(), int(DirectoryPolicy::Initials));
        WorkProfileEditor reopened(*account, *service, nullptr);
        QCOMPARE(reopened.findChild<QComboBox*>("workNameFormat")->currentIndex(), int(DirectoryPolicy::Initials));
        QVERIFY(!service->enabled());
#endif
        mirrors->setPlainText(QStringLiteral("ftp://invalid.example"));
        next->click();
        QVERIFY(mirrors->isVisible());
        mirrors->setPlainText(QStringLiteral("https://mirror.example"));
        next->click();
        QCOMPARE(stack.count(), 0);
        QCOMPARE(manager.allAccounts().first()->record()->mirrors.size(), 1);
        showFirstRun(stack, manager);
        QCOMPARE(stack.count(), 0);
    }

    void signInTabOrderMatchesVisibleFields()
    {
        LoginDialog dialog(nullptr);
        dialog.show();
        QCoreApplication::processEvents();
        auto* signIn = dialog.findChild<QPushButton*>(QStringLiteral("login_pushButton"));
        QVERIFY(signIn);
        QVERIFY(signIn->isDefault());
        const QStringList names{
            QStringLiteral("domain_lineEdit"), QStringLiteral("mirrorsEdit"), QStringLiteral("serverDisplayName"),
            QStringLiteral("personalAccessTokenCheck"), QStringLiteral("username_lineEdit"),
            QStringLiteral("password_lineEdit"), QStringLiteral("cancel_pushButton"),
            QStringLiteral("login_pushButton")
        };
        for (int i = 0; i + 1 < names.size(); ++i) {
            auto* current = dialog.findChild<QWidget*>(names.at(i));
            auto* expected = dialog.findChild<QWidget*>(names.at(i + 1));
            QVERIFY(current);
            QVERIFY(expected);
            QWidget* next = current->nextInFocusChain();
            while (next != current && (!(next->focusPolicy() & Qt::TabFocus)
                   || !next->isVisible() || !next->isEnabled()))
                next = next->nextInFocusChain();
            QCOMPARE(next, expected);
        }
    }

    void firstLoginTabOrderFollowsVisibleSsoActions()
    {
        QWidget host;
        LoginDialog dialog(&host);
        dialog.embed();
        auto* password = dialog.findChild<QLineEdit*>("password_lineEdit");
        auto* sso = dialog.findChild<QPushButton*>("firstLoginSso");
        auto* paste = dialog.findChild<QPushButton*>("firstLoginPasteReturnUrl");
        auto* login = dialog.findChild<QPushButton*>("login_pushButton");
        QVERIFY(password && sso && paste && login);
        host.show();
        host.activateWindow();
        password->setFocus();
        QTRY_VERIFY(password->hasFocus());
        QTest::keyClick(password, Qt::Key_Tab);
        QVERIFY(login->hasFocus());
        sso->show();
        QTest::keyClick(login, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(sso->hasFocus());
        QTest::keyClick(sso, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(password->hasFocus());
        QTest::keyClick(password, Qt::Key_Tab);
        QVERIFY(sso->hasFocus());
        paste->show();
        QTest::keyClick(sso, Qt::Key_Tab);
        QVERIFY(paste->hasFocus());
        QTest::keyClick(paste, Qt::Key_Tab);
        QVERIFY(login->hasFocus());
    }

    void rejectsFailedAndIdentityFreeResponses()
    {
        const QJsonDocument empty(QJsonObject{});
        const QJsonDocument valid(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("me")}
        });
        const auto networkFailure = validateLoginResponse(
            QNetworkReply::HostNotFoundError, 0, empty);
        QVERIFY(!networkFailure.accepted);
        QVERIFY(networkFailure.retryable);
        QVERIFY(!validateLoginResponse(QNetworkReply::NoError, 200, empty).accepted);
        const auto rejected = validateLoginResponse(
            QNetworkReply::ContentAccessDenied, 401, empty);
        QVERIFY(!rejected.accepted);
        QVERIFY(!rejected.retryable);
        QVERIFY(validateLoginResponse(QNetworkReply::InternalServerError, 500, empty).retryable);
        QVERIFY(validateLoginResponse(QNetworkReply::NoError, 200, valid).accepted);
        const QJsonDocument badRequest(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("api.user.login.invalid")},
            {QStringLiteral("message"), QStringLiteral("Rejected secret-value")}
        });
        const auto failure = describeLoginFailure(QNetworkReply::ProtocolInvalidOperationError,
            400, badRequest, {}, {QStringLiteral("secret-value")});
        QCOMPARE(failure.summary, QStringLiteral("Server rejected the request."));
        QVERIFY(failure.details.contains(QStringLiteral("HTTP 400")));
        QVERIFY(failure.details.contains(QStringLiteral("api.user.login.invalid")));
        QVERIFY(!failure.details.contains(QStringLiteral("secret-value")));
        const auto tls = describeLoginFailure(QNetworkReply::SslHandshakeFailedError,
            0, empty, {QStringLiteral("Certificate verification failed")});
        QCOMPARE(tls.summary, QStringLiteral("TLS certificate verification failed."));
        QVERIFY(tls.details.contains(QStringLiteral("Certificate verification failed")));
    }

    void corporateVpnGatewaysCannotInvalidateSavedTokens()
    {
        // Proxy filters may replace /users/me with arbitrary 403, 404, 302
        // or even 200 HTML while the actual Mattermost token remains valid.
        const QJsonDocument empty(QJsonObject{});
        for (const int status : {200, 302, 403, 404, 407, 429, 503}) {
            const auto result = validateLoginResponse(
                QNetworkReply::ContentAccessDenied, status, empty, true);
            QVERIFY(!result.accepted);
            QVERIFY(result.retryable);
        }
        const auto gateway401 = validateLoginResponse(
            QNetworkReply::AuthenticationRequiredError, 401, empty, true);
        QVERIFY(!gateway401.accepted);
        QVERIFY(gateway401.retryable);

        const QJsonDocument confirmedMattermost401(QJsonObject {
            {QStringLiteral("id"),
             QStringLiteral("api.context.session_expired.app_error")},
            {QStringLiteral("status_code"), 401},
            {QStringLiteral("message"), QStringLiteral("session expired")}
        });
        const auto rejected = validateLoginResponse(
            QNetworkReply::AuthenticationRequiredError, 401,
            confirmedMattermost401, true);
        QVERIFY(!rejected.accepted);
        QVERIFY(!rejected.retryable);

        // Password-login semantics must remain unchanged: 403/404 from the
        // credential form do not create a background login retry loop.
        QVERIFY(!validateLoginResponse(
            QNetworkReply::ContentAccessDenied, 403, empty).retryable);
        QVERIFY(!validateLoginResponse(
            QNetworkReply::ContentNotFoundError, 404, empty).retryable);
    }

    void migrationVersionRegistryAndIncompleteLegacyPreservation()
    {
        int count = 0;
        const auto* steps = MigrationManager::steps(&count);
        QCOMPARE(count, MigrationManager::LatestVersion);
        QCOMPARE(steps[0].version, 1);
        QCOMPARE(QString::fromLatin1(steps[0].introducedOn),
                 QStringLiteral("2026-11-22"));
        QCOMPARE(QString::fromLatin1(steps[0].name),
                 QStringLiteral("legacy-single-account-login"));

        auto* settings = MLOptions::instance();
        const QStringList keys {QStringLiteral("domain"),
                                QStringLiteral("username"),
                                QStringLiteral("token")};
        QVector<QString> previous;
        for (const QString& key : keys)
            previous.append(settings->value<QString>(key));
        const int previousVersion = settings->value<int>(
            QStringLiteral("migrations/version"), 0);

        AccountManager accounts;
        MigrationManager migrations(accounts);
        settings->setValue<int>(QStringLiteral("migrations/version"), 0);
        settings->setValue<QString>(QStringLiteral("domain"), QString());
        settings->setValue<QString>(QStringLiteral("username"), QString());
        settings->setValue<QString>(QStringLiteral("token"), QStringLiteral("secret"));
        MigrationManager::Result result = MigrationManager::Result::Complete;
        migrations.run([&](MigrationManager::Result next) { result = next; });
        QVERIFY(result == MigrationManager::Result::ManualSignInRequired);
        QCOMPARE(settings->value<int>(QStringLiteral("migrations/version")), 0);
        QCOMPARE(settings->value<QString>(QStringLiteral("token")),
                 QStringLiteral("secret"));

        // With no legacy source, migration completes immediately and the
        // stored version advances; restarting doesn't mutate it.
        settings->setValue<QString>(QStringLiteral("token"), {});
        settings->setValue<int>(QStringLiteral("migrations/version"), 0);
        migrations.run([&](MigrationManager::Result next) { result = next; });
        QVERIFY(result == MigrationManager::Result::Complete);
        QCOMPARE(settings->value<int>(QStringLiteral("migrations/version")), 1);
        migrations.run([&](MigrationManager::Result next) { result = next; });
        QVERIFY(result == MigrationManager::Result::Complete);
        QCOMPARE(settings->value<int>(QStringLiteral("migrations/version")), 1);

        // The single-account importer starts without a local ID. Even an
        // existing keyring token must survive a restart under its assigned ID.
        LoginHttpServer server;
        server.offline = false;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const auto url = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        const auto user = QStringLiteral("test-user");
        const auto oldLayout = settings->value<QByteArray>("workspaces/layout");
        settings->setValue<QString>("domain", url);
        settings->setValue<QString>("username", user);
        settings->setValue<int>("migrations/version", 0);
        SessionTokenStore::useInMemoryBackendForTests(false);
        migrations.run([&](MigrationManager::Result next) { result = next; });
        QTRY_VERIFY(result == MigrationManager::Result::Unavailable);
        QCOMPARE(server.identityRequests, 0);
        QCOMPARE(settings->value<int>("migrations/version"), 0);
        SessionTokenStore::useInMemoryBackendForTests();
        const auto legacy = SessionTokenStore::legacyKeys(url, user);
        SessionTokenStore::write(this, legacy.first(), "legacy-session");
        migrations.run([&](MigrationManager::Result next) { result = next; });
        QTRY_VERIFY(result == MigrationManager::Result::Complete);
        QCOMPARE(accounts.allAccounts().size(), 1);
        SessionTokenStore::remove(legacy);
        AccountManager restored;
        QVERIFY(restored.loadFromOptions());
        const auto id = accounts.allAccounts().first()->id();
        QVERIFY(restored.account(id));
        restored.restoreAccount(id);
        QTRY_VERIFY(restored.account(id)->backend());
        QCOMPARE(server.identityRequests, 2);
        settings->setValue<QByteArray>("workspaces/layout", oldLayout);

        // Newer settings must never be downgraded or rewritten.
        settings->setValue<int>(QStringLiteral("migrations/version"), 999);
        migrations.run([&](MigrationManager::Result next) { result = next; });
        QVERIFY(result == MigrationManager::Result::UnsupportedVersion);
        QCOMPARE(settings->value<int>(QStringLiteral("migrations/version")), 999);
        QVERIFY(settings->value<QString>(QStringLiteral("token")).isEmpty());

        for (int i = 0; i < keys.size(); ++i)
            settings->setValue<QString>(keys[i], previous[i]);
        settings->setValue<int>(QStringLiteral("migrations/version"),
                                previousVersion);
    }

    void additionalAccountLoginNeverAutoRestoresLastUsedToken()
    {
        auto* settings = MLOptions::instance();
        const QString oldDomain = settings->value<QString>(QStringLiteral("domain"));
        const QString oldUsername = settings->value<QString>(QStringLiteral("username"));
        const QString oldToken = settings->value<QString>(QStringLiteral("token"));
        settings->setValue(QStringLiteral("domain"),
                           QStringLiteral("https://other.example.test/"));
        settings->setValue(QStringLiteral("username"),
                           QStringLiteral("previous-account"));
        settings->setValue(QStringLiteral("token"),
                           QStringLiteral("old-saved-token"));

        AccountManager manager;
        {
            LoginDialog addDialog(nullptr);
            auto* host = addDialog.findChild<QLineEdit*>(
                QStringLiteral("domain_lineEdit"));
            auto* progress = addDialog.findChild<QLabel*>(
                QStringLiteral("loginInProgressLabel"));
            QVERIFY(host);
            QVERIFY(progress);
            QVERIFY(host->isEnabled());
            QVERIFY(progress->isHidden());
            QVERIFY(manager.empty());
            QVERIFY(manager.findChildren<Backend*>().isEmpty());
        }
        settings->setValue(QStringLiteral("domain"), oldDomain);
        settings->setValue(QStringLiteral("username"), oldUsername);
        settings->setValue(QStringLiteral("token"), oldToken);
    }

    void reauthenticationEditorIsBoundToSavedAccount()
    {
        auto* settings = MLOptions::instance();
        const QString oldDomain = settings->value<QString>(QStringLiteral("domain"));
        const QString oldUser = settings->value<QString>(QStringLiteral("username"));
        AccountManager manager;
        LoginHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString endpoint = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        WorkspaceLayout layout;
        const QString userId = QStringLiteral("abcdefghijklmnopqrstuvwxyz");
        const QString id = layout.upsertAuthenticatedAccount(endpoint,
            userId, QStringLiteral("alice@example.org"), QStringLiteral("Work"));
        QVERIFY(manager.load(layout.toJson()));
        auto* account = manager.beginAccountEdit(id);
        QVERIFY(account);
        QSignalSpy changes(account, &Account::stateChanged);
        LoginDialog editor(nullptr, endpoint, QStringLiteral("alice@example.org"), account);
        editor.setAttribute(Qt::WA_DeleteOnClose, false);
        editor.configureExistingAccount(QStringLiteral("Work"), userId);
        editor.show();
        QCoreApplication::processEvents();
        auto* domain = editor.findChild<QLineEdit*>(QStringLiteral("domain_lineEdit"));
        auto* user = editor.findChild<QLineEdit*>(QStringLiteral("username_lineEdit"));
        auto* password = editor.findChild<QLineEdit*>(QStringLiteral("password_lineEdit"));
        auto* tokenMode = editor.findChild<QCheckBox*>(
            QStringLiteral("personalAccessTokenCheck"));
        QVERIFY(domain);
        QVERIFY(user);
        QVERIFY(password);
        QVERIFY(tokenMode);
        QCOMPARE(domain->text(), endpoint);
        QCOMPARE(user->text(), QStringLiteral("alice@example.org"));
        QVERIFY(!domain->isReadOnly());
        QVERIFY(!user->isReadOnly());
        QVERIFY(domain->isVisible() && user->isVisible() && password->isVisible());
        QVERIFY(domain->isEnabled() && user->isEnabled() && password->isEnabled());
        QVERIFY(password->text().isEmpty());
        QVERIFY(!tokenMode->isChecked());
        tokenMode->setChecked(true);
        QCOMPARE(password->placeholderText(), QStringLiteral("Personal access token"));
        QVERIFY(password->echoMode() == QLineEdit::Password);
        QCOMPARE(settings->value<QString>(QStringLiteral("domain")), oldDomain);
        QCOMPARE(settings->value<QString>(QStringLiteral("username")), oldUser);
        auto* alias = editor.findChild<QLineEdit*>(QStringLiteral("serverDisplayName"));
        auto* save = editor.findChild<QPushButton*>(QStringLiteral("login_pushButton"));
        QVERIFY(alias && alias->isVisible() && alias->isEnabled());
        QVERIFY(save);
        auto* idEdit = editor.findChild<QLineEdit*>(QStringLiteral("serverUserIdInfo"));
        QVERIFY(idEdit && idEdit->isVisible() && idEdit->isReadOnly());
        QCOMPARE(idEdit->text(), userId);
        QVERIFY(idEdit->height() >= idEdit->sizeHint().height());
        QVERIFY(idEdit->width() >= idEdit->fontMetrics().horizontalAdvance(userId) + 14);
        QVERIFY(editor.rect().contains(idEdit->geometry()));
        // Send real window mouse events, then type through the focused
        // field. Merely checking readOnly/enabled misses overlapping widgets
        // and focus failures on the actual form.
        for (auto* edit : {domain, alias, user, password}) {
            const QString original = edit->text();
            const auto point = edit->mapTo(&editor, edit->rect().center());
            QCOMPARE(editor.childAt(point), static_cast<QWidget*>(edit));
            QVERIFY(edit->height() >= edit->minimumSizeHint().height());
            QTest::mouseClick(editor.windowHandle(), Qt::LeftButton, Qt::NoModifier, point);
            QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget*>(edit));
            edit->selectAll();
            QTest::keyClicks(edit, "edited");
            QCOMPARE(edit->text(), QStringLiteral("edited"));
            edit->setText(original);
        }
        QSignalSpy accepted(&editor, &QDialog::accepted);
        // Sign in requires credentials. Saving without signing in is explicit.
        user->setText(QStringLiteral("alice"));
        QVERIFY(!idEdit->isVisible());
        QVERIFY(editor.findChild<QPushButton*>("saveWithoutLogin")->isVisible());
        save->click();
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(account->record()->loginName, QStringLiteral("alice@example.org"));
        user->setText(QStringLiteral("alice@example.org"));
        auto* mirrors = editor.findChild<QPlainTextEdit*>(QStringLiteral("mirrorsEdit"));
        QVERIFY(mirrors && mirrors->isVisible());
        mirrors->setPlainText(QStringLiteral("invalid"));
        save->click();
        QCOMPARE(accepted.count(), 0);
        QVERIFY(account->record()->mirrors.isEmpty());
        mirrors->setPlainText(QStringLiteral("https://mirror.invalid/base/"));
        alias->setText(QStringLiteral("New name"));
        save->click();
        QCOMPARE(accepted.count(), 1);
        QVERIFY(!editor.submittedNewCredentials());
        QCOMPARE(account->record()->mirrors, QStringList{QStringLiteral("https://mirror.invalid/base")});
        QCOMPARE(account->record()->name, QStringLiteral("New name"));
        QCOMPARE(account->state(), AccountConnectionState::Disconnected);
        QCOMPARE(changes.count(), 0);
        QVERIFY(!account->backend());
        QVERIFY(!account->loginInProgress());
    }

    void failedEndpointEditKeepsSettingsButDropsSecretOnClose()
    {
        SessionTokenStore::useInMemoryBackendForTests(true);
        LoginHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const auto endpoint = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        const auto previous = endpoint + QStringLiteral("previous");
        WorkspaceLayout layout;
        const auto id = layout.upsertAuthenticatedAccount(previous, "previous-id", "user-a", "Server A");
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* item = manager.beginAccountEdit(id);
        QVERIFY(item);
        const auto token = QStringLiteral("sample-access-token");
        {
            LoginDialog editor(nullptr, previous, "user-a", item);
            editor.setAttribute(Qt::WA_DeleteOnClose, false);
            editor.configureExistingAccount("Server A", "previous-id");
            editor.show();
            editor.findChild<QLineEdit*>("domain_lineEdit")->setText(endpoint);
            editor.findChild<QLineEdit*>("username_lineEdit")->setText("user-b");
            editor.findChild<QCheckBox*>("personalAccessTokenCheck")->setChecked(true);
            auto* secret = editor.findChild<QLineEdit*>("password_lineEdit");
            secret->setText(token);
            editor.findChild<QPlainTextEdit*>("mirrorsEdit")->setPlainText("https://mirror.invalid/");
            auto* submit = editor.findChild<QPushButton*>("login_pushButton");
            submit->click();
            QCOMPARE(item->record()->serverBaseUrl, endpoint);
            QCOMPARE(item->record()->loginName, QStringLiteral("user-b"));
            QVERIFY(item->record()->serverUserId.isEmpty());
            QTRY_VERIFY(submit->isEnabled());
            QVERIFY(editor.isVisible());
            QVERIFY(!item->backend());
            QCOMPARE(secret->text(), token);
            QCOMPARE(item->record()->mirrors, QStringList{QStringLiteral("https://mirror.invalid")});
            QVERIFY(!manager.layout().toJson().contains(token.toUtf8()));
            editor.reject();
            QVERIFY(secret->text().isEmpty());
            QVERIFY(!secret->isUndoAvailable());
        }
        const auto saved = *item->record();
        LoginDialog retry(nullptr, saved.serverBaseUrl, saved.loginName, item);
        retry.setAttribute(Qt::WA_DeleteOnClose, false);
        retry.configureExistingAccount(saved.name, saved.serverUserId);
        retry.show();
        auto* secret = retry.findChild<QLineEdit*>("password_lineEdit");
        QVERIFY(secret->text().isEmpty());
        QCOMPARE(secret->echoMode(), QLineEdit::Password);
        QVERIFY(!retry.findChild<QLineEdit*>("serverUserIdInfo")->isVisible());
        QCOMPARE(retry.findChild<QPlainTextEdit*>("mirrorsEdit")->toPlainText(), QStringLiteral("https://mirror.invalid"));
        auto* error = retry.findChild<QLabel*>("error_label");
        QVERIFY(!error->text().isEmpty());
        QCOMPARE(error->text(), item->lastLoginFailure().summary);
        if (!item->lastLoginFailure().details.isEmpty()) QVERIFY(!error->toolTip().isEmpty());
        retry.findChild<QCheckBox*>("personalAccessTokenCheck")->setChecked(true);
        secret->setText(token);
        auto* domain = retry.findChild<QLineEdit*>("domain_lineEdit");
        domain->setText(previous);
        QVERIFY(secret->text().isEmpty());
        domain->setText(endpoint);
        auto* submit = retry.findChild<QPushButton*>("login_pushButton");
        submit->click();
        QVERIFY(!item->loginInProgress() && retry.isVisible());
        server.offline = false;
        secret->setText(token);
        submit->click();
        QTRY_COMPARE(retry.result(), int(QDialog::Accepted));
        QVERIFY(item->backend());
        QCOMPARE(item->record()->id, id);
        QCOMPARE(item->record()->serverBaseUrl, endpoint);
        QCOMPARE(item->record()->serverUserId, QStringLiteral("user-id"));
        QVERIFY(secret->text().isEmpty());
    }

    void manualPasswordWithUnavailableKeyring_data()
    {
        QTest::addColumn<bool>("waitForFailure");
        QTest::newRow("read-pending") << false;
        QTest::newRow("retry-scheduled") << true;
    }

    void manualPasswordWithUnavailableKeyring()
    {
        QFETCH(bool, waitForFailure);
        SessionTokenStore::useInMemoryBackendForTests(false);
        LoginHttpServer server;
        server.offline = false;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QString endpoint = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        const QString login = QStringLiteral("test-user");
        const QString userId = QStringLiteral("user-id");
        WorkspaceLayout layout;
        const QString id = layout.upsertAuthenticatedAccount(endpoint, userId, login, login);
        AccountManager manager;
        QVERIFY(manager.load(layout.toJson()));
        auto* account = manager.beginAccountEdit(id);
        QVERIFY(account);
        LoginDialog editor(nullptr, endpoint, login, account);
        editor.setAttribute(Qt::WA_DeleteOnClose, false);
        editor.configureExistingAccount(login, userId);
        auto* password = editor.findChild<QLineEdit*>(QStringLiteral("password_lineEdit"));
        auto* save = editor.findChild<QPushButton*>(QStringLiteral("login_pushButton"));
        QVERIFY(password && save);
        password->setText(QStringLiteral("sample-password"));
        QSignalSpy stored(&manager, &AccountManager::credentialsStored);
        QSignalSpy failed(&manager, &AccountManager::tokenStorageFailed);
        manager.restoreAccount(id);
        QVERIFY(account->readingSavedToken());
        if (waitForFailure) {
            QTRY_COMPARE(account->state(), AccountConnectionState::Unavailable);
        }
        save->click();
        QVERIFY(!account->readingSavedToken());
        QTRY_COMPARE(editor.result(), int(QDialog::Accepted));
        QCoreApplication::processEvents();
        QCOMPARE(account->state(), AccountConnectionState::Connected);
        QVERIFY(account->backend());
        QCOMPARE(account->backend()->networkSession().token(), QStringLiteral("issued-token"));
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(stored.count(), 0);
        SessionTokenStore::useInMemoryBackendForTests();
    }

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    void localSessionSurvivesRestart_data()
    {
        QTest::addColumn<bool>("keyringRecovered");
        QTest::newRow("logout") << false;
        QTest::newRow("promote") << true;
    }

    void localSessionSurvivesRestart()
    {
        QFETCH(bool, keyringRecovered);
        if (QSysInfo::machineUniqueId().isEmpty() || !LocalMessageCrypto::isAvailable())
            QSKIP("Machine ID and QCA AES-GCM required");
        LoginHttpServer server;
        server.offline = false;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        WorkspaceLayout layout;
        BackendLoginData credentials;
        credentials.domain = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        credentials.username = QStringLiteral("test-user");
        credentials.token = QStringLiteral("test-session-token");
        const QString id = layout.upsertAuthenticatedAccount(credentials.domain,
            QStringLiteral("user-id"), credentials.username, credentials.username);
        const auto name = QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256).toHex();
        QFile file(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
                       .filePath(QStringLiteral("sessions/") + QString::fromLatin1(name)));
        SessionTokenStore::useInMemoryBackendForTests(false);
        {
            AccountManager manager;
            QVERIFY(manager.load(layout.toJson()));
            auto* account = manager.account(id);
            QVERIFY(account);
            QSignalSpy failed(&manager, &AccountManager::tokenStorageFailed);
            account->login(credentials, credentials.username);
            QTRY_COMPARE(failed.count(), 1);
            QVERIFY(!file.exists());
            QVERIFY(account->rememberSessionLocally());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY(!file.readAll().contains(credentials.token.toUtf8()));
            QVERIFY(!(file.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
            file.close();
        }
        SessionTokenStore::useInMemoryBackendForTests(keyringRecovered);
        AccountManager restored;
        QVERIFY(restored.loadFromOptions());
        auto* account = restored.account(id);
        QVERIFY(account);
        restored.restoreAccount(id);
        QTRY_COMPARE(account->state(), AccountConnectionState::Connected);
        QCOMPARE(account->backend()->networkSession().token(), credentials.token);
        if (keyringRecovered) {
            QTRY_VERIFY(!file.exists());
            QString promoted;
            SessionTokenStore::read(this, SessionTokenStore::keysFor(*account->record()),
                [&promoted](SessionTokenStore::ReadStatus, const QString& token) { promoted = token; });
            QTRY_COMPARE(promoted, credentials.token);
        } else {
            QVERIFY(file.exists());
            QVERIFY(restored.requestLogout(*account->backend()));
            QVERIFY(!file.exists());
        }
        SessionTokenStore::useInMemoryBackendForTests();
    }
#endif

    void callsSupport_data()
    {
        QTest::addColumn<QByteArray>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<bool>("supported");
        QTest::newRow("missing") << QByteArray("404 Not Found") << QByteArray("{}") << false;
        QTest::newRow("forbidden") << QByteArray("403 Forbidden") << QByteArray("{}") << false;
        QTest::newRow("proxy") << QByteArray("200 OK") << QByteArray("<html/>") << false;
        QTest::newRow("audio-only") << QByteArray("200 OK")
                                    << QByteArray(R"({"EnableVideo":false})") << true;
    }

    void callsSupport()
    {
        QFETCH(QByteArray, status);
        QFETCH(QByteArray, body);
        QFETCH(bool, supported);
        LoginHttpServer server;
        server.offline = false;
        server.callsStatus = status;
        server.callsBody = body;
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
        auto* backend = account->backend();
        QSignalSpy resolved(backend, &Backend::callsSupportChanged);
        QVERIFY(!backend->callsSupported());
        backend->checkCallsSupport();
        backend->checkCallsSupport();
        QTRY_COMPARE(resolved.count(), 1);
        QCOMPARE(backend->callsSupported(), supported);
        backend->checkCallsSupport();
        QCOMPARE(server.callsRequests, 1);
        QCOMPARE(backend->callsSupported(), supported);
    }

    void accountLoginValidatesAndRetries()
    {
        LoginHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* account = manager.createAccount();
        int failed = 0, authenticated = 0;
        const auto done = [&](bool ok, const QString&) { ok ? ++authenticated : ++failed; };
        BackendLoginData credentials;
        QVERIFY(Account::validateCredentials(credentials) == Account::CredentialError::InvalidServer);
        credentials.domain = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        QVERIFY(Account::validateCredentials(credentials) == Account::CredentialError::MissingCredentials);
        account->login(credentials, {}, done);
        QCOMPARE(failed, 1);
        QVERIFY(!account->loginInProgress());
        credentials.username = QStringLiteral("test-user");
        credentials.token = QStringLiteral("test-token");
        account->login(credentials, {}, done);
        QCOMPARE(account->state(), AccountConnectionState::Connecting);
        account->login(credentials, {}, done);
        QCOMPARE(failed, 2);
        QTRY_COMPARE(failed, 3);
        QCOMPARE(server.identityRequests, 1);
        QVERIFY(!account->loginInProgress());

        server.offline = false;
        account->login(credentials, {}, done, Account::TokenPersistence::AlreadyStored);
        QTRY_COMPARE(authenticated, 1);
        QCOMPARE(server.identityRequests, 2);
        QCOMPARE(account->state(), AccountConnectionState::Connected);
        QVERIFY(account->backend()->loggedIn());
        account->login(credentials, {}, done);
        QCOMPARE(failed, 4);
    }

    void accountLoginCancelsBeforeRetry()
    {
        LoginHttpServer stalled;
        LoginHttpServer replacement;
        stalled.holdResponses = true;
        replacement.offline = false;
        QVERIFY(stalled.listen(QHostAddress::LocalHost));
        QVERIFY(replacement.listen(QHostAddress::LocalHost));
        AccountManager manager;
        auto* account = manager.createAccount();
        int callbacks = 0;
        bool authenticated = false;
        const auto done = [&](bool ok, const QString&) { ++callbacks; authenticated = ok; };
        BackendLoginData credentials;
        credentials.domain = QStringLiteral("http://127.0.0.1:%1/").arg(stalled.serverPort());
        credentials.username = QStringLiteral("old-user");
        credentials.token = QStringLiteral("old-token");
        account->login(credentials, {}, done);
        QTRY_COMPARE(stalled.identityRequests, 1);
        account->cancelLogin();
        QVERIFY(!account->loginInProgress());
        QVERIFY(!account->backend());

        credentials.domain = QStringLiteral("http://127.0.0.1:%1/").arg(replacement.serverPort());
        credentials.username = QStringLiteral("new-user");
        credentials.token = QStringLiteral("new-token");
        account->login(credentials, {}, done);
        QTRY_COMPARE(callbacks, 1);
        QVERIFY(authenticated);
        QCOMPARE(replacement.identityRequests, 1);
        QCOMPARE(account->record()->loginName, credentials.username);
        QCOMPARE(account->record()->name, QStringLiteral("127.0.0.1 — test-user"));
        QVERIFY(account->backend()->loggedIn());
    }

    void canCancelInFlightSavedSessionAndConnectToAnotherServer()
    {
        LoginHttpServer stalled;
        LoginHttpServer replacement;
        stalled.holdResponses = true;
        replacement.offline = false;
        QVERIFY(stalled.listen(QHostAddress::LocalHost));
        QVERIFY(replacement.listen(QHostAddress::LocalHost));

        Backend backend;
        BackendLoginData oldLogin;
        oldLogin.domain = QStringLiteral("http://127.0.0.1:%1/")
            .arg(stalled.serverPort());
        oldLogin.username = QStringLiteral("old-user");
        oldLogin.token = QStringLiteral("old-session-token");

        bool canceledCallbackInvoked = false;
        backend.login(oldLogin, [&](const QString&) {
            canceledCallbackInvoked = true;
        });
        QTRY_COMPARE(stalled.identityRequests, 1);
        backend.cancelPendingLogin();
        QVERIFY(!backend.loggedIn());

        BackendLoginData newLogin;
        newLogin.domain = QStringLiteral("http://127.0.0.1:%1/")
            .arg(replacement.serverPort());
        newLogin.username = QStringLiteral("new-user");
        newLogin.token = QStringLiteral("new-session-token");
        bool completed = false;
        QString resultToken;
        backend.login(newLogin, [&](const QString& token) {
            resultToken = token;
            completed = true;
        });
        QTRY_VERIFY(completed);
        QCOMPARE(resultToken, newLogin.token);
        QCOMPARE(replacement.identityRequests, 1);
        QVERIFY(!canceledCallbackInvoked);
        QVERIFY(backend.getStorage().loginUser);
        QCOMPARE(backend.getStorage().loginUser->id,
                 QStringLiteral("user-id"));
    }

    void doesNotEnterMainWindowWithEmptyProfileAndRecoversOnRetry()
    {
        LoginHttpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        Backend backend;
        BackendLoginData credentials;
        credentials.domain = QStringLiteral("http://127.0.0.1:%1/")
            .arg(server.serverPort());
        credentials.username = QStringLiteral("test-user");
        credentials.token = QStringLiteral("saved-token");

        bool firstFinished = false;
        QString firstToken;
        backend.login(credentials, [&](const QString& token) {
            firstFinished = true;
            firstToken = token;
        });
        QTRY_VERIFY(firstFinished);
        QVERIFY(firstToken.isEmpty());
        QVERIFY(backend.getStorage().loginUser == nullptr);
        QVERIFY(backend.lastLoginFailureTransient());

        server.offline = false;
        bool secondFinished = false;
        QString secondToken;
        backend.login(credentials, [&](const QString& token) {
            secondFinished = true;
            secondToken = token;
        });
        QTRY_VERIFY(secondFinished);
        QCOMPARE(secondToken, credentials.token);
        QVERIFY(backend.getStorage().loginUser);
        QCOMPARE(backend.getStorage().loginUser->id,
                 QStringLiteral("user-id"));
        QVERIFY(!backend.lastLoginFailureTransient());
    }
};

QTEST_MAIN(LoginBootstrapTest)
#include "LoginBootstrapTest.moc"
