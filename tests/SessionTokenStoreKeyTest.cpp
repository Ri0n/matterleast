#include <QtTest>
#include <QUuid>
#include "backend/SessionTokenStore.h"

using namespace Mattermost;

class SessionTokenStoreKeyTest final : public QObject
{
    Q_OBJECT
private slots:
    void stalledSecretService()
    {
        if (!qEnvironmentVariableIsSet("MATTERLEAST_TEST_STALLED_SERVICE"))
            QSKIP("Requires the isolated stalled activation fixture");

        QObject context;
        const QString server = QStringLiteral("https://server.invalid");
        const QString user = QStringLiteral("user-a");
        const auto keys = SessionTokenStore::keysFor({user, {}, server, user, user});
        QElapsedTimer elapsed;
        elapsed.start();
        qint64 heartbeat = -1;
        QTimer::singleShot(100, &context, [&] { heartbeat = elapsed.elapsed(); });
        int reads = 0;
        auto onRead = [&](SessionTokenStore::ReadStatus status, const QString& token) {
            QVERIFY(status == SessionTokenStore::ReadStatus::Unavailable);
            QVERIFY(token.isEmpty());
            ++reads;
        };
        SessionTokenStore::read(&context, keys, onRead);
        SessionTokenStore::read(&context, SessionTokenStore::legacyKeys(server, user), onRead);
        {
            QObject discarded;
            SessionTokenStore::read(&discarded, keys, onRead);
        }
        QTRY_COMPARE_WITH_TIMEOUT(reads, 2, 4000);
        QVERIFY(heartbeat >= 0 && heartbeat < 1000);
        QVERIFY(elapsed.elapsed() >= 1000 && elapsed.elapsed() < 4000);

        elapsed.restart();
        bool completed = false;
        SessionTokenStore::write(&context, keys.first(), QStringLiteral("synthetic-token"),
                                 [&](bool ok) {
            QVERIFY(!ok);
            completed = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(completed, 1000);
        QVERIFY(elapsed.elapsed() < 1000);
    }

    void packagedKeyringRoundTrip()
    {
        if (!qEnvironmentVariableIsSet("MATTERLEAST_TEST_PACKAGED_KEYRING"))
            QSKIP("Requires an isolated Secret Service session");

        QObject context;
        const QString server = QStringLiteral("https://keyring-test.invalid");
        const QString user = QUuid::createUuid().toString();
        const auto keys = SessionTokenStore::keysFor({user, {}, server, user, user});
        const QString value = QStringLiteral("synthetic-test-token");
        bool completed = false;
        bool written = false;
        SessionTokenStore::write(&context, keys.first(), value, [&](bool ok) {
            written = ok;
            completed = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(completed, 10000);
        QVERIFY(written);

        auto status = SessionTokenStore::ReadStatus::Unavailable;
        QString actual;
        completed = false;
        SessionTokenStore::read(&context, keys,
            [&](SessionTokenStore::ReadStatus result, const QString& token) {
                status = result;
                actual = token;
                completed = true;
            });
        QTRY_VERIFY_WITH_TIMEOUT(completed, 10000);
        QVERIFY(status == SessionTokenStore::ReadStatus::Found);
        QCOMPARE(actual, value);

        SessionTokenStore::remove(keys);
        completed = false;
        SessionTokenStore::read(&context, keys,
            [&](SessionTokenStore::ReadStatus result, const QString&) {
                status = result;
                completed = true;
            });
        QTRY_VERIFY_WITH_TIMEOUT(completed, 10000);
        QVERIFY(status == SessionTokenStore::ReadStatus::NotFound);
    }

    void rootSlashDoesNotChangeStoredKey()
    {
        const QString user = QStringLiteral("alice");
        const QString plain = SessionTokenStore::legacyKeys(
            QStringLiteral("https://chat.example.invalid"), user).first();
        const QString slash = SessionTokenStore::legacyKeys(
            QStringLiteral("https://chat.example.invalid/"), user).first();
        QCOMPARE(slash, plain);
        QVERIFY(plain.startsWith(QStringLiteral("login-token-v1-a7ef21a1ddcc")));
    }

    void differentAccountOrInstallationPathRemainsDistinct()
    {
        const QString server = QStringLiteral("https://chat.example.org/App");
        const QString user = QStringLiteral("alice");
        const auto key = [&](const QString& id, const QString& url, const QString& remote) {
            return SessionTokenStore::keysFor({id, {}, url, remote, user}).first();
        };
        const auto first = key("local", server, user);
        QCOMPARE(first, key("local", server + '/', user));
        QVERIFY(first.startsWith(QStringLiteral("login-token-v2-")));
        QVERIFY(first != key("other", server, user));
        QVERIFY(first != key("local", server, "bob"));
        QVERIFY(first != key("local", server.toLower(), user));
        QVERIFY(first != key("local", "https://other.example.org/App", user));
    }
};

QTEST_GUILESS_MAIN(SessionTokenStoreKeyTest)
#include "SessionTokenStoreKeyTest.moc"
