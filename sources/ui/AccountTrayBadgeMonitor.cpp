#include "AccountTrayBadgeMonitor.h"

#include <QGuiApplication>
#include <QLoggingCategory>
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

#if defined(Q_OS_LINUX) && defined(MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS)
#include "notifications/LauncherEntry.h"
#elif defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QAbstractNativeEventFilter>
#include <qt_windows.h>
#endif

namespace Mattermost {

namespace {

void setApplicationBadge(std::uint32_t count)
{
#if defined(Q_OS_LINUX) && defined(MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS)
    sendLauncherUpdate(launcherBadgeProperties(count));
#elif QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    qGuiApp->setBadgeNumber(count);
#else
    Q_UNUSED(count)
#endif
}

#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
// Explorer can create the button after the initial count or recreate it
// after a tray restore. Replay the current value only once the button exists.
class TaskbarBadgeRestore final : public QObject, public QAbstractNativeEventFilter
{
public:
    explicit TaskbarBadgeRestore(AccountTrayBadgeMonitor& monitor)
        : QObject(&monitor), monitor_(monitor)
    {
        qGuiApp->installNativeEventFilter(this);
    }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override
    {
        if (created_ && static_cast<MSG*>(message)->message == created_) {
            const auto count = monitor_.aggregate().attentionCount;
            if (count)
                setApplicationBadge(count);
        }
        return false;
    }

private:
    AccountTrayBadgeMonitor& monitor_;
    const UINT created_ = RegisterWindowMessageW(L"TaskbarButtonCreated");
};
#endif

} // namespace

Q_LOGGING_CATEGORY(lcTrayActivityTrace, "mattermost.activity.trace", QtWarningMsg)

AccountTrayBadgeMonitor::AccountTrayBadgeMonitor(QSystemTrayIcon& tray)
    : QObject(&tray), tray_(tray)
{
#if defined(Q_OS_WIN) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    new TaskbarBadgeRestore(*this);
#endif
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
    connect(&account.conversations(), &ConversationsManager::channelActivityChanged, context, changed);
    connect(&account.conversations(), &ConversationsManager::categoriesChanged,
            context, changed);
    connect(&owner, &Backend::onAllTeamChannelsPopulated, context, changed);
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
            && attentionMuteAllowsEntry(entry.muted, entry.isThread() && !entry.synthetic)) {
            if (!entry.isThread() && !owner.getStorage().getChannelById(entry.channelId)) {
                qCDebug(lcTrayActivityTrace).nospace()
                    << "TRAY_SKIPPED account=" << account.id() << " channel=" << entry.channelId
                    << " reason=missing-channel";
                continue;
            }
            ++count;
            qCDebug(lcTrayActivityTrace).nospace()
                << "TRAY_ENTRY account=" << account.id()
                << " channel=" << entry.channelId << " thread=" << entry.threadId
                << " channelAvailable=" << (owner.getStorage().getChannelById(entry.channelId) != nullptr)
                << " unread=" << entry.unread << " mentioned=" << entry.mentioned
                << " unreadReplies=" << entry.unreadReplies << " unreadMentions=" << entry.unreadMentions
                << " synthetic=" << entry.synthetic << " muted=" << entry.muted
                << " readPending=" << entry.readAcknowledgementPending;
        }
    }

    bool unreadChannel = false;
    if (count == 0) {
        auto& sidebar = account.conversations();
        for (const auto& id : sidebar.unreadCandidates()) {
            const auto* channel = owner.getStorage().getChannelById(id);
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

    qCDebug(lcTrayActivityTrace).nospace()
        << "TRAY_ACCOUNT account=" << account.id() << " attention=" << count
        << " unreadChannel=" << unreadChannel;
    badges_.update(&owner, count, unreadChannel);
    updateIcon();
}

void AccountTrayBadgeMonitor::updateIcon()
{
    const auto next = aggregate();
    if (next.attentionCount == displayed_.attentionCount
        && next.hasUnreadChannel == displayed_.hasUnreadChannel)
        return;
    qCDebug(lcTrayActivityTrace).nospace()
        << "TRAY_ICON attention=" << next.attentionCount
        << " unreadChannel=" << next.hasUnreadChannel;
    if (next.attentionCount != displayed_.attentionCount)
        setApplicationBadge(next.attentionCount);
    displayed_ = next;
    tray_.setIcon(IconUtils::applicationIcon(next.attentionCount, next.hasUnreadChannel));
}

} // namespace Mattermost
