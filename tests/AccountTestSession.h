#pragma once

#include <memory>

#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/AttachmentService.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/PostRepository.h"
#include "backend/ConversationsManager.h"
#include "backend/FollowingModel.h"
#include "backend/PendingPostService.h"
#include "backend/DraftService.h"
#include "navigation/AppNavigationService.h"
#include "mainwindow.h"

namespace Mattermost {

// Tests seed storage and provide loopback transport independently of real
// authentication. Use the real Account session construction and service graph;
// the returned owner destroys the session before the enclosing Account.
class AccountTestSession
{
public:
    static Account& createAccount(AccountManager& manager, const QString& id)
    {
        return *manager.ensureAccount(id);
    }

    static bool present(MainWindow& window, Account& account)
    {
        return window.synchronizeAccountSession(account);
    }

    static void retire(Account& account)
    {
        account.suspendBackend();
        account.releaseBackend();
    }

    static std::unique_ptr<Backend> create(Account& account)
    {
        auto session = std::unique_ptr<Backend>(account.createPendingBackend());
        if (!session)
            qFatal("AccountTestSession requires an empty account session");
        account.storage()->attachSession(&session->networkSession());
        account.bindSessionServices(session.get());
        account.observeBackend(session.get());
        account.setState(AccountConnectionState::Connected);
        emit account.sessionChanged(session.get());
        return session;
    }
};

// One ordinary account/session. Explicit multi-account and real login tests
// continue to use AccountTestSession's static setup and retirement functions.
struct SingleAccountTestSession
{
    explicit SingleAccountTestSession(const QString& id)
        : account(AccountTestSession::createAccount(manager, id)),
          session(AccountTestSession::create(account)), backend(*session) {}

    AccountManager manager;
    Account& account;
    std::unique_ptr<Backend> session;
    Backend& backend;
};

} // namespace Mattermost
