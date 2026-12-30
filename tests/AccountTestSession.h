#pragma once

#include <memory>

#include "backend/Account.h"
#include "backend/ActiveDirectory.h"
#include <QDateTime>
#include "backend/AccountManager.h"
#include "backend/AttachmentService.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/UserPreferencesSync.h"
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

    static void seedFollowing(FollowingModel& model, const FollowingModel::Summary& thread)
    {
        const auto channels = model.applyThreadSnapshot({thread});
        emit model.threadSnapshotReady(channels);
        emit model.changed({});
    }

    static bool present(MainWindow& window, Account& account)
    {
        return window.synchronizeAccountSession(account);
    }

    static Backend* beginSavedRestore(Account& account)
    {
        return account.createPendingBackend({}, true);
    }

    static void failSavedRestore(Account& account, bool retryable)
    {
        account.restoreFailed(retryable);
    }

    static void retire(Account& account)
    {
        account.suspendBackend();
        account.releaseBackend();
    }

    // Synthetic authentication must initialize the session-owned preference
    // stream just as Backend's real login completion does.
    static BackendUser* seedLoginUser(Backend& backend, const QJsonObject& user)
    {
        auto* result = backend.getStorage().addUser(user, true);
        if (result)
            backend.preferences().start(result->id);
        return result;
    }

#ifdef MATTERLEAST_HAS_DIRECTORY
    static void simulateDirectoryProbe(ActiveDirectory& directory, const QString& login)
    {
        ActiveDirectory::Entry entry;
        entry.login = login;
        entry.personal = QStringLiteral("Фамилия Имя Отчество");
        directory.acceptProbe(QStringLiteral("user-a"), QStringLiteral("test.invalid"), entry);
    }

    static bool directoryRequestPending(const ActiveDirectory& directory, const QString& login)
    {
        return directory.pending.contains(login);
    }

    static void seedDirectoryName(ActiveDirectory& directory, const QString& login, const QString& display)
    {
        directory.realm = QStringLiteral("test.invalid");
        directory.providerId = QStringLiteral("test-provider");
        auto* entry = new ActiveDirectory::Entry;
        entry->login = login;
        entry->display = display;
        entry->personal = QStringLiteral("Фамилия Имя Отчество");
        entry->full = true;
        entry->details.phone = QStringLiteral("private-field");
        directory.source = DirectoryPolicy::Display;
        entry->expires = QDateTime::currentMSecsSinceEpoch() + 60000;
        directory.cache.insert(login, entry);
        emit directory.changed();
    }
#endif

    static void installDraftStore(Account& account, DraftService::KeyRequest key)
    {
        Q_ASSERT(!account._drafts);
        account._drafts = std::make_unique<DraftService>(*account.storage(), nullptr, std::move(key));
    }

    static std::unique_ptr<Backend> create(Account& account)
    {
        auto session = std::unique_ptr<Backend>(account.createPendingBackend());
        if (!session)
            qFatal("AccountTestSession requires an empty account session");
        account.storage()->attachSession(&session->networkSession());
        if (const auto* user = account.storage()->loginUser)
            session->preferences().start(user->id);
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
