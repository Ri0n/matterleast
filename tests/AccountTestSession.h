#pragma once

#include <memory>
#include <QCoreApplication>
#include <QEvent>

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
        // A replacement is allowed only after the retirement continuation,
        // even if this fixture has synchronously deleted the old Backend.
        if (account._retiringSession && !account._session)
            QCoreApplication::sendPostedEvents(&account, QEvent::MetaCall);
        auto session = std::unique_ptr<Backend>(account.createPendingBackend());
        if (!session)
            qFatal("AccountTestSession requires a fully retired previous session");
        account.setState(AccountConnectionState::Connected);
        account.storage()->attachSession(&session->networkSession());
        account.posts().setBackend(session.get());
        account.conversations().setBackend(session.get());
        account.following().setBackend(session.get());
        account.outbox().setBackend(session.get());
        account.drafts().setBackend(session.get());
        account.navigation().setBackend(session.get());
        account.attachments().setBackend(session.get());
        emit account.sessionChanged(session.get());
        return session;
    }
};

} // namespace Mattermost
