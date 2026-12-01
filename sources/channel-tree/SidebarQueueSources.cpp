#include "SidebarQueueSources.h"

#include <utility>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/FollowingModel.h"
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
        if (it->account && it->backend) result.insert(it.key(), it->account.data());
    return result;
}

void SidebarQueueSources::setPageHost(ChannelPageHost& host)
{
    pageHost_ = &host;
}

const BackendChannel* SidebarQueueSources::currentChannel(Backend& owner) const
{
    auto* page = pageHost_ ? pageHost_->currentPage() : nullptr;
    return page && page->account()->storage() == &owner.getStorage()
        ? &page->getChannel() : nullptr;
}

void SidebarQueueSources::setAccounts(const Accounts& accounts)
{
    for (const QString& id : sources_.keys()) {
        auto* next = accounts.value(id);
        if (!next || account(id) != next || backend(id) != next->backend() || !backend(id))
            remove(id);
    }
    for (auto it = accounts.cbegin(); it != accounts.cend(); ++it) {
        auto* account = it.value();
        if (!account || !account->backend() || sources_.contains(it.key())) continue;
        const QString id = it.key();
        Backend* owner = account->backend();
        Source source;
        source.account = account;
        source.backend = owner;
        source.context = new QObject(this);
        sources_.insert(id, source);
        auto* context = source.context;
        const QPointer<Backend> guard(owner);
        connect(owner, &QObject::destroyed, context, [this, id] {
            remove(id);
            changed_();
        });
        auto& model = account->following();
        connect(&model, &FollowingModel::changed, context, [this] { changed_(); });
        connect(&UserProfileService::instance(*owner), &UserProfileService::profileResolved,
                context, [this, guard, id](const QString& userId) {
            if (!guard) return;
            if (auto* user = guard->getStorage().getUserById(userId))
                userChanged_(id, *user);
        });
        connect(&account->emojiRegistry(), &EmojiRegistry::customEmojiAdded,
                context, [this, guard, id](const QString& name) {
            if (!guard) return;
            const auto users = sources_.value(id).users;
            for (const BackendUser* user : users)
                if (UserStatusEmoji::name(*user) == name)
                    userChanged_(id, *user);
        });
        model.ensureThreadsFresh();
    }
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
