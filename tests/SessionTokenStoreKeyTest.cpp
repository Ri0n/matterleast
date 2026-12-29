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
        SessionTokenStore::read(&context, server, user, onRead);
        SessionTokenStore::read(&context, server, QStringLiteral("user-b"), onRead);
        {
            QObject discarded;
            SessionTokenStore::read(&discarded, server, user, onRead);
        }
        QTRY_COMPARE_WITH_TIMEOUT(reads, 2, 4000);
        QVERIFY(heartbeat >= 0 && heartbeat < 1000);
        QVERIFY(elapsed.elapsed() >= 1000 && elapsed.elapsed() < 4000);

        elapsed.restart();
        bool completed = false;
        SessionTokenStore::write(&context, server, user, QStringLiteral("synthetic-token"),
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
        const QString value = QStringLiteral("synthetic-test-token");
        bool completed = false;
        bool written = false;
        SessionTokenStore::write(&context, server, user, value, [&](bool ok) {
            written = ok;
            completed = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(completed, 10000);
        QVERIFY(written);

        auto status = SessionTokenStore::ReadStatus::Unavailable;
        QString actual;
        completed = false;
        SessionTokenStore::read(&context, server, user,
            [&](SessionTokenStore::ReadStatus result, const QString& token) {
                status = result;
                actual = token;
                completed = true;
            });
        QTRY_VERIFY_WITH_TIMEOUT(completed, 10000);
        QVERIFY(status == SessionTokenStore::ReadStatus::Found);
        QCOMPARE(actual, value);

        SessionTokenStore::remove(&context, server, user);
        completed = false;
        SessionTokenStore::read(&context, server, user,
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
        const QString plain = SessionTokenStore::keyFor(
            QStringLiteral("https://chat.example.invalid"), user);
        const QString slash = SessionTokenStore::keyFor(
            QStringLiteral("https://chat.example.invalid/"), user);
        QCOMPARE(slash, plain);
        QVERIFY(plain.startsWith(QStringLiteral("login-token-v1-a7ef21a1ddcc")));
    }

    void differentAccountOrInstallationPathRemainsDistinct()
    {
        const auto first = SessionTokenStore::keyFor(
            QStringLiteral("https://chat.example.org/"), QStringLiteral("alice"));
        const auto second = SessionTokenStore::keyFor(
            QStringLiteral("https://chat.example.org/"), QStringLiteral("bob"));
        const auto installed = SessionTokenStore::keyFor(
            QStringLiteral("https://chat.example.org/mm/"), QStringLiteral("alice"));
        QVERIFY(first != second);
        QVERIFY(first != installed);
    }
};

QTEST_GUILESS_MAIN(SessionTokenStoreKeyTest)
#include "SessionTokenStoreKeyTest.moc"
