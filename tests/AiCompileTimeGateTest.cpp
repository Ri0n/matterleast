#include <QtTest>

#include <QWidget>

#include "SettingsWindow.h"
#ifdef MATTERLEAST_ENABLE_AI
#include "ai/AiThreadMcpServer.h"
#include "backend/Backend.h"
#include "AccountTestSession.h"
#endif

using namespace Mattermost;

class AiCompileTimeGateTest final : public QObject
{
    Q_OBJECT

private slots:
    void aiMcpServerIsScopedToItsBackend()
    {
#ifdef MATTERLEAST_ENABLE_AI
        AccountManager manager;
        auto& firstAccount = AccountTestSession::createAccount(manager, QStringLiteral("first"));
        auto& secondAccount = AccountTestSession::createAccount(manager, QStringLiteral("second"));
        auto firstSession = AccountTestSession::create(firstAccount);
        auto secondSession = AccountTestSession::create(secondAccount);
        Backend& firstBackend = *firstSession;
        Backend& secondBackend = *secondSession;
        auto& first = AiThreadMcpServer::instance(firstBackend, firstAccount.posts());
        auto& second = AiThreadMcpServer::instance(secondBackend, secondAccount.posts());
        QVERIFY(&first != &second);
        QCOMPARE(&first, &AiThreadMcpServer::instance(firstBackend, firstAccount.posts()));
        QCOMPARE(&second, &AiThreadMcpServer::instance(secondBackend, secondAccount.posts()));
        QCOMPARE(first.parent(), static_cast<QObject*>(&firstBackend));
        QCOMPARE(second.parent(), static_cast<QObject*>(&secondBackend));
        QVERIFY(!first.listening());
        QVERIFY(!second.listening());
#else
        QSKIP("AI MCP is intentionally not part of this build");
#endif
    }

    void aiSettingsMatchBuildFlag()
    {
        SettingsWindow dialog;
        const bool foundAiTab =
            dialog.findChild<QWidget*>(QStringLiteral("aiSettingsTab")) != nullptr;
#ifdef MATTERLEAST_ENABLE_AI
        QVERIFY2(foundAiTab, "AI settings must exist in opt-in builds");
#else
        QVERIFY2(!foundAiTab, "AI settings must not exist in standard builds");
#endif
    }
};

QTEST_MAIN(AiCompileTimeGateTest)
#include "AiCompileTimeGateTest.moc"
