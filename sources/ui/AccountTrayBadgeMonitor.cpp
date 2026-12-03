#include "AccountTrayBadgeMonitor.h"

#include <QPointer>
#include <QSystemTrayIcon>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/FollowingModel.h"
#include "backend/ConversationsManager.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/FollowingPresentation.h"
#include "ui/IconUtils.h"
#include "ui/TrayBadgePolicy.h"

namespace Mattermost {

AccountTrayBadgeMonitor::AccountTrayBadgeMonitor(QSystemTrayIcon& tray)
    : QObject(&tray), tray_(tray)
{
}

void AccountTrayBadgeMonitor::watch(Account& account)
{
    auto* session = account.backend();
    if (!session || subscriptions_.contains(session)) return;
    auto& owner = *session;
    auto* context = new QObject(this);
    subscriptions_.insert(&owner, context);
    QPointer<Backend> guard(&owner);
    auto changed = [this, guard, accountGuard = QPointer<Account>(&account)] {
        if (accountGuard && guard && accountGuard->backend() == guard.data())
            refresh(*accountGuard, *guard);
    };
    auto& following = account.following();
    connect(&following, &FollowingModel::changed, context, changed);
    connect(&account.conversations(), &ConversationsManager::categoriesChanged,
            context, changed);
    connect(&owner, &QObject::destroyed, context, [this, key = &owner] {
        unwatch(key);
    });
    following.ensureThreadsFresh();
    refresh(account, owner);
}

void AccountTrayBadgeMonitor::unwatch(const Backend* owner)
{
    delete subscriptions_.take(owner);
    badges_.remove(owner);
    updateIcon();
}

void AccountTrayBadgeMonitor::refresh(Account& account, Backend& owner)
{
    if (!subscriptions_.contains(&owner)) return;
    std::uint32_t count = 0;
    for (const auto& entry : account.following().entries()) {
        if (entry.requiresAttention()
            && attentionMuteAllowsEntry(entry.muted, entry.isThread() && !entry.synthetic))
            ++count;
    }

    bool unreadChannel = false;
    if (count == 0) {
        auto& sidebar = account.conversations();
        for (const auto* channel : owner.getStorage().channels) {
            if (!channel || channel->delete_at != 0) continue;
            const bool publicOrPrivate = channel->type == BackendChannel::publicChannel
                || channel->type == BackendChannel::privateChannel;
            if (!publicOrPrivate || sidebar.isChannelMuted(*channel)
                || !sidebar.isChannelUnread(*channel))
                continue;
            if (isTrayUnreadChannel(publicOrPrivate,
                                    sidebar.isChannelTracked(channel->id),
                                    false, true)) {
                unreadChannel = true;
                break;
            }
        }
    }

    badges_.update(&owner, count, unreadChannel);
    updateIcon();
}

void AccountTrayBadgeMonitor::updateIcon()
{
    const auto next = aggregate();
    if (next.attentionCount == displayed_.attentionCount
        && next.hasUnreadChannel == displayed_.hasUnreadChannel)
        return;
    displayed_ = next;
    tray_.setIcon(IconUtils::applicationIcon(next.attentionCount, next.hasUnreadChannel));
}

} // namespace Mattermost
