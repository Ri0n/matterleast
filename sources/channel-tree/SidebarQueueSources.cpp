#include "SidebarQueueSources.h"

#include <utility>

#include "backend/Account.h"
#include "backend/FollowingModel.h"
#include "backend/Storage.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"

namespace Mattermost {

SidebarQueueSources::SidebarQueueSources(QObject* parent, std::function<void()> changed,
                    UserChanged userChanged)
    : QObject(parent), sources_(this)
{
    const auto refresh = [changed](const QString&) { changed(); };
    connect(&sources_, &SidebarChannelSources::accountRemoved, this, refresh);
    connect(&sources_, &SidebarChannelSources::sessionChanged, this, refresh);
    connect(&sources_, &SidebarChannelSources::followingChanged, this, refresh);

    const auto notify = [this, userChanged](const QString& id, const QString& userId) {
        if (auto* owner = account(id))
            if (auto* user = owner->storage()->getUserById(userId))
                userChanged(id, *user);
    };
    connect(&sources_, &SidebarChannelSources::profileResolved, this, notify);
    connect(&sources_, &SidebarChannelSources::userVisualsChanged, this, notify);
    connect(&sources_, &SidebarChannelSources::userCustomStatusChanged, this, notify);
    connect(&sources_, &SidebarChannelSources::customEmojiAdded, this,
        [this, notify](const QString& id, const QString& name) {
            auto* owner = account(id);
            if (!owner)
                return;
            for (const auto& userId : sources_.observedUserIds(id))
                if (const auto* user = owner->storage()->getUserById(userId);
                    user && UserCustomStatus::name(*user) == name)
                    notify(id, userId);
        });
}

QString SidebarQueueSources::key(const QString& accountId, const QString& destination)
{
    return accountId + QChar(0x1f) + destination;
}

SidebarQueueSources::Accounts SidebarQueueSources::accounts() const
{
    Accounts result;
    for (const auto& id : sources_.ids())
        if (auto* owner = account(id))
            result.insert(id, owner);
    return result;
}

void SidebarQueueSources::setAccounts(const Accounts& accounts)
{
    for (const auto& id : sources_.ids())
        if (account(id) != accounts.value(id) || !account(id))
            sources_.detach(id, false);
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it)
        if (it.value() && it.key() == it.value()->id())
            sources_.watchAccount(*it.value());
}

void SidebarQueueSources::refreshThreads()
{
    for (auto* owner : accounts())
        owner->following().ensureThreadsFresh();
}

} // namespace Mattermost
