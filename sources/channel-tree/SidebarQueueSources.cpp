#include "SidebarQueueSources.h"

#include <utility>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/FollowingModel.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "ui/UserStatusEmoji.h"
#include "navigation/ChannelPageHost.h"
#include "chat-area/ChatArea.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

SidebarQueueSources::SidebarQueueSources(QObject* parent, std::function<void()> changed,
                    UserChanged userChanged)
    : QObject(parent), changed_(std::move(changed)),
      userChanged_(std::move(userChanged))
{
}

SidebarQueueSources::~SidebarQueueSources() = default;

QString SidebarQueueSources::key(const QString& accountId, const QString& destination)
{
    return accountId + QChar(0x1f) + destination;
}

Account* SidebarQueueSources::account(const QString& accountId) const
{
    return sources_.value(accountId).account.data();
}

Backend* SidebarQueueSources::backend(const QString& accountId) const
{
    auto it = sources_.constFind(accountId);
    return it == sources_.cend() ? nullptr : it->backend.data();
}

SidebarQueueSources::Accounts SidebarQueueSources::accounts() const
{
    Accounts result;
    for (auto it = sources_.cbegin(); it != sources_.cend(); ++it)
        if (it->account) result.insert(it.key(), it->account.data());
    return result;
}

void SidebarQueueSources::setPageHost(ChannelPageHost& host)
{
    pageHost_ = &host;
}

const BackendChannel* SidebarQueueSources::currentChannel(const Account& owner) const
{
    auto* page = pageHost_ ? pageHost_->currentPage() : nullptr;
    return page && page->account() == &owner
        ? &page->getChannel() : nullptr;
}

void SidebarQueueSources::setAccounts(const Accounts& accounts)
{
    for (const QString& id : sources_.keys()) {
        if (account(id) != accounts.value(id) || !account(id))
            remove(id);
    }
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        auto* owner = it.value();
        if (!owner || sources_.contains(it.key())) continue;
        const QString id = it.key();
        Source source;
        source.account = owner;
        source.context = new QObject(this);
        sources_.insert(id, source);
        auto* context = source.context;
        connect(owner, &QObject::destroyed, context, [this, id] {
            remove(id);
            changed_();
        });
        connect(owner, &Account::sessionChanged, context, [this, id](Backend* session) {
            bindSession(id, session);
            changed_();
        });
        auto& model = owner->following();
        connect(&model, &FollowingModel::changed, context, [this] { changed_(); });
        connect(&owner->emojiRegistry(), &EmojiRegistry::customEmojiAdded,
                context, [this, id](const QString& name) {
            const auto users = sources_.value(id).users;
            for (const BackendUser* user : users)
                if (UserStatusEmoji::name(*user) == name)
                    userChanged_(id, *user);
        });
        bindSession(id, owner->backend());
    }
}

void SidebarQueueSources::bindSession(const QString& id, Backend* session)
{
    auto it = sources_.find(id);
    if (it == sources_.end() || !it->account
        || (it->backend == session && (session || !it->sessionContext)))
        return;
    delete it->sessionContext;
    it->sessionContext = nullptr;
    it->backend = session;
    if (!session) return;
    auto* context = new QObject(it->context);
    it->sessionContext = context;
    const QPointer<Backend> guard(session);
    const auto detach = [this, id] {
        bindSession(id, nullptr);
        changed_();
    };
    connect(session, &Backend::sessionEnding, context, detach);
    connect(session, &QObject::destroyed, context, detach);
    connect(&UserProfileService::instance(*session), &UserProfileService::profileResolved,
            context, [this, guard, id](const QString& userId) {
        if (!guard || backend(id) != guard.data()) return;
        if (auto* owner = account(id))
            if (auto* user = owner->storage()->getUserById(userId))
                userChanged_(id, *user);
    });
    it->account->following().ensureThreadsFresh();
}

void SidebarQueueSources::observeUser(const QString& id, BackendUser& user)
{
    auto it = sources_.find(id);
    if (it == sources_.end() || it->users.contains(&user)) return;
    it->users.insert(&user);
    QObject* context = it->context;
    auto notify = [this, id, &user] { userChanged_(id, user); };
    connect(&user, &BackendUser::onStatusChanged, context, notify);
    connect(&user, &BackendUser::onAvatarChanged, context, notify);
    connect(&user, &BackendUser::onCustomStatusChanged, context, notify);
    connect(&user, &QObject::destroyed, context, [this, id, key = &user] {
        auto sourceIt = sources_.find(id);
        if (sourceIt != sources_.end()) sourceIt->users.remove(key);
    });
}

void SidebarQueueSources::refreshThreads()
{
    for (auto* owner : accounts())
        owner->following().ensureThreadsFresh();
}


void SidebarQueueSources::remove(const QString& id)
{
    auto source = sources_.take(id);
    delete source.context;
}

} // namespace Mattermost
