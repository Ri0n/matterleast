#pragma once

#include <functional>

#include "SidebarChannelSources.h"

namespace Mattermost {

class Account;
class Backend;
class BackendUser;

// Queue-specific policy over the common account/session/profile subscriptions.
class SidebarQueueSources final : public QObject
{
public:
    using Accounts = QMap<QString, Account*>;
    using UserChanged = std::function<void(const QString&, const BackendUser&)>;

    SidebarQueueSources(QObject* parent, std::function<void()> changed,
                        UserChanged userChanged);

    static QString key(const QString& accountId, const QString& destination);
    Account* account(const QString& id) const { return sources_.account(id); }
    Backend* backend(const QString& id) const { return sources_.backend(id); }
    Accounts accounts() const;
    void setAccounts(const Accounts& accounts);
    void observeUser(const QString& id, BackendUser& user) { sources_.observeUser(id, user); }
    void refreshThreads();

private:
    SidebarChannelSources sources_;
};

} // namespace Mattermost
