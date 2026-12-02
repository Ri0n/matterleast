/**
 * @file ChannelQuickList.cpp
 * @brief Followed conversation queue used by the Following sidebar tab.
 */

#include "ChannelQuickList.h"
#include "graphics/AvatarImage.h"
#include "SidebarQueueRows.h"

#include <utility>

#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QTimer>
#include <QVariant>
#include <QVector>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/FollowingActivationPolicy.h"
#include "channel-tree/FollowingNavigation.h"
#include "channel-tree/SidebarItem.h"
#include "ui/UserStatusEmoji.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ChannelPageHost.h"
#include "chat-area/ChatArea.h"

namespace Mattermost {
namespace {

constexpr int FollowingKeyRole = SidebarQueueRows::KeyRole;

} // namespace

ChannelQuickList::ChannelQuickList(QWidget* parent)
    : SidebarTreeView(parent)
    , sources_(this, *sidebarModel(), [this] { refresh(); },
               [this](const QString& id, const BackendUser& user) { updateDirectUser(id, user); })
{
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setUniformRowHeights(true);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setItemDelegate(new ChannelItemDelegate(this));
    header()->setSectionResizeMode(0, QHeaderView::Stretch);

    connect(this, &SidebarTreeView::currentItemChanged, this,
            [this](SidebarTreeNode* current, SidebarTreeNode*) {
        if (refreshing_ || retainedKey_.isEmpty()) {
            return;
        }
        const QString currentKey = current
            ? current->data(FollowingKeyRole).toString() : QString();
        if (currentKey != retainedKey_) {
            releaseSelectionRetention();
        }
    });

    connect(this, &SidebarTreeView::customContextMenuRequested, this,
            [this](const QPoint& pos) {
        SidebarTreeNode* item = itemAt(pos);
        if (!item) {
            return;
        }
        const QString channelId = item->data(SidebarItem::ChannelIdRole).toString();
        if (!channelId.isEmpty()) {
            if (auto* owner = sources_.backend(item->data(SidebarItem::AccountIdRole).toString()))
                emit channelContextMenuRequested(channelId, viewport()->mapToGlobal(pos), owner);
        }
    });
}

void ChannelQuickList::setPageHost(ChannelPageHost& host)
{
    pageHost_ = &host;
}

void ChannelQuickList::initialize(Account& account, Mode)
{
    setAccounts({{account.id(), &account}});
}

void ChannelQuickList::setAccounts(const SidebarQueueSources::Accounts& accounts)
{
    auto* retained = accounts.value(retainedAccountId_);
    if (sources_.account(retainedAccountId_) != retained)
        releaseSelectionRetention();
    sources_.setAccounts(accounts);
    refresh();
}

void ChannelQuickList::setUnreadFilters(const UnreadViewFilters& filters)
{
    if (unreadFilters_.following == filters.following
        && unreadFilters_.channels == filters.channels
        && unreadFilters_.muted == filters.muted) {
        return;
    }
    releaseSelectionRetention();
    unreadFilters_ = filters;
    refresh();
}

void ChannelQuickList::keyPressEvent(QKeyEvent* event)
{
    if (event && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        activateItem(currentItem());
        event->accept();
        return;
    }
    SidebarTreeView::keyPressEvent(event);
}

void ChannelQuickList::mousePressEvent(QMouseEvent* event)
{
    // Context menus must not change the selected conversation.
    if (event && event->button() == Qt::RightButton) {
        event->accept();
        return;
    }
    SidebarTreeNode* pressedItem = nullptr;
    if (event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        pressedItem = itemAt(event->position().toPoint());
#else
        pressedItem = itemAt(event->pos());
#endif
    }

    auto* account = pressedItem
        ? sources_.account(pressedItem->data(SidebarItem::AccountIdRole).toString()) : nullptr;
    if (event && event->button() == Qt::MiddleButton && pressedItem && account) {
        auto* model = &account->following();
        const QString channelId =
            pressedItem->data(SidebarItem::ChannelIdRole).toString();
        const QString threadId =
            pressedItem->data(SidebarItem::ThreadIdRole).toString();
        const FollowingModel::Entry* entry =
            model->findEntry(channelId, threadId);
        if (entry || (threadId.isEmpty() && !channelId.isEmpty())) {
            auto& navigation = account->navigation();
            if (entry && entry->isThread()) {
                if (entry->synthetic) {
                    navigation.openPostInTab(entry->threadId);
                } else {
                    navigation.openThreadInTab(entry->channelId, entry->threadId);
                }
            } else {
                // Channels-only rows have no FollowingModel entry.
                navigation.openChannelInTab(channelId);
            }
            event->accept();
            return;
        }
    }

    const bool leftActivation = event && event->button() == Qt::LeftButton;
    const QPersistentModelIndex pressed(indexFromItem(pressedItem));
    SidebarTreeView::mousePressEvent(event);
    if (leftActivation && pressed.isValid()) {
        activateItem(itemFromIndex(pressed));
    }
}

void ChannelQuickList::mouseReleaseEvent(QMouseEvent* event)
{
    if (event && event->button() == Qt::RightButton) {
        event->accept();
        return;
    }
    SidebarTreeView::mouseReleaseEvent(event);
}

void ChannelQuickList::showEvent(QShowEvent* event)
{
    SidebarTreeView::showEvent(event);
    sources_.refreshThreads();
}

void ChannelQuickList::refreshThreads()
{
    sources_.refreshThreads();
}

void ChannelQuickList::activateItem(SidebarTreeNode* current)
{
    if (refreshing_ || !current) return;
    const QString accountId = current->data(SidebarItem::AccountIdRole).toString();
    Backend* owner = sources_.backend(accountId);
    auto* account = sources_.account(accountId);
    if (!account) return;
    auto* model = &account->following();
    const QPointer<Backend> sourceGuard(owner);
    const QString key = current->data(FollowingKeyRole).toString();
    const bool repeatedActivation =
        !key.isEmpty() && lastActivatedKey_ == key;
    if (retainedKey_ != key) {
        retainedEntry_.reset();
        retainedFromFollowing_ = false;
    }
    retainedKey_ = key;
    retainedAccountId_ = accountId;

    const QString channelId = current->data(SidebarItem::ChannelIdRole).toString();
    const QString threadId = current->data(SidebarItem::ThreadIdRole).toString();
    // Only treat this row as a Following destination when that source is
    // enabled. The same channel may be present through Channels alone.
    const FollowingModel::Entry* modelEntry = unreadFilters_.following
        ? model->findEntry(channelId, threadId) : nullptr;
    if (modelEntry) {
        retainedEntry_ = *modelEntry;
        retainedFromFollowing_ = true;
    }

    const FollowingModel::Entry* entry = modelEntry;
    if (!entry && retainedEntry_
        && retainedEntry_->channelId == channelId
        && retainedEntry_->threadId == threadId) {
        entry = &*retainedEntry_;
    }
    // Public/private unread channels are projections of ConversationsManager,
    // not synthetic FollowingModel entries. Keep an ephemeral selection
    // snapshot for click stability, without creating a second read cursor.
    if (!entry && threadId.isEmpty()
        && (unreadFilters_.channels || unreadFilters_.muted)) {
        BackendChannel* channel = account->storage()->getChannelById(channelId);
        auto& sidebar = account->conversations();
        if (channel && includeChannelInUnread(
                channel->type == BackendChannel::publicChannel
                    || channel->type == BackendChannel::privateChannel,
                sidebar.isChannelTracked(channelId),
                sidebar.isChannelUnread(*channel),
                sidebar.isChannelMuted(*channel), unreadFilters_)) {
            FollowingModel::Entry ephemeral;
            ephemeral.kind = FollowingModel::Kind::Conversation;
            ephemeral.channelId = channelId;
            ephemeral.unread = true;
            ephemeral.muted = sidebar.isChannelMuted(*channel);
            ephemeral.lastReplyAt = sidebar.channelActivityTime(*channel);
            retainedEntry_ = std::move(ephemeral);
            retainedFromFollowing_ = false;
            entry = &*retainedEntry_;
        }
    }
    if (!entry) {
        return;
    }

    lastActivatedKey_ = key;

    if (entry->isThread()) {
        openThread(*account, *entry);
        return;
    }

    BackendChannel* channel = account->storage()->getChannelById(channelId);
    if (!channel) {
        if (owner) emit channelSelected(channelId, owner);
        return;
    }

    auto* page = pageHost_ ? pageHost_->currentPage() : nullptr;
    const BackendChannel* currentChannel = page && page->account() == account
        ? &page->getChannel() : nullptr;
    if (shouldPreserveRepeatedConversationActivation(
            entry->isThread(),
            entry->channelId,
            currentChannel ? currentChannel->id : QString(),
            repeatedActivation)) {
        account->navigation().openChannel(channelId);
        return;
    }

    if (!owner) {
        if (entry->resumeState == FollowingModel::ResumeState::FirstUnread
            && channel->postIdToPost.contains(entry->firstUnreadPostId))
            account->navigation().openPost(entry->firstUnreadPostId);
        else
            account->navigation().openChannel(channelId);
        return;
    }

    if (!modelEntry) {
        // A Channels-source row has no FollowingModel resume cursor. Resolve
        // the server's unread boundary without inventing model membership.
        QPointer<ChannelQuickList> guard(this);
        const QString requestedKey = key;
        const bool rootsOnly = account->conversations()
                                   .usesRootUnreadCounts(*channel);
        const auto request = account->navigation().beginNavigation();
        owner->retrieveChannelUnreadPost(
            *channel, [guard, sourceGuard, accountId, channelId, requestedKey, request](const QString& postId) {
                if (!guard || !sourceGuard
                    || guard->sources_.backend(accountId) != sourceGuard.data()
                || !guard->sources_.account(accountId)
                    || !guard->sources_.account(accountId)->navigation().isNavigationCurrent(request)
                    || guard->retainedKey_ != requestedKey
                    || guard->lastActivatedKey_ != requestedKey) {
                    return;
                }
                BackendChannel* currentChannel =
                    sourceGuard->getStorage().getChannelById(channelId);
                if (!currentChannel) return;
                if (!postId.isEmpty()) {
                    guard->sources_.account(accountId)->navigation().openPost(postId);
                } else {
                    guard->sources_.account(accountId)->navigation().openChannel(channelId);
                }
            }, rootsOnly);
        return;
    }

    if (entry->resumeState == FollowingModel::ResumeState::FirstUnread
        && !entry->firstUnreadPostId.isEmpty()) {
        account->navigation().openPost(entry->firstUnreadPostId);
        return;
    }
    if (entry->resumeState == FollowingModel::ResumeState::AtEnd) {
        account->navigation().openChannel(channelId);
        return;
    }

    if (currentChannel == channel && !entry->requiresAttention()) {
        account->navigation().openChannel(channelId);
        return;
    }

    QPointer<ChannelQuickList> guard(this);
    const QString requestedKey = key;
    const auto request = account->navigation().beginNavigation();
    owner->retrieveChannelUnreadPost(
        *channel, [guard, sourceGuard, accountId, channelId, requestedKey, request](const QString& postId) {
            if (!guard || !sourceGuard
                || guard->sources_.backend(accountId) != sourceGuard.data()
                || !guard->sources_.account(accountId)
                || !guard->sources_.account(accountId)->navigation().isNavigationCurrent(request)
                || guard->retainedKey_ != requestedKey) {
                return;
            }

            const FollowingModel::Entry* current = guard->sources_.account(accountId)->following().findEntry(channelId);
            if (!current || current->resumeState == FollowingModel::ResumeState::AtEnd) {
                guard->sources_.account(accountId)->navigation().openChannel(channelId);
                return;
            }
            if (current->resumeState == FollowingModel::ResumeState::FirstUnread
                && !current->firstUnreadPostId.isEmpty()) {
                guard->sources_.account(accountId)->navigation().openPost(
                    current->firstUnreadPostId);
                return;
            }

            BackendChannel* currentChannel =
                sourceGuard->getStorage().getChannelById(channelId);
            if (!postId.isEmpty() && currentChannel
                && !isStaleConversationResumeTarget(*current, *currentChannel, postId)) {
                guard->sources_.account(accountId)->navigation().openPost(postId);
            } else {
                guard->sources_.account(accountId)->navigation().openChannel(channelId);
            }
        });
}

void ChannelQuickList::releaseSelectionRetention()
{
    if (retainedKey_.isEmpty() && !retainedEntry_) {
        return;
    }

    retainedAccountId_.clear();
    retainedKey_.clear();
    lastActivatedKey_.clear();
    retainedEntry_.reset();
    retainedFromFollowing_ = false;
    QTimer::singleShot(0, this, [this] {
        if (!refreshing_) {
            refresh();
        }
    });
}

void ChannelQuickList::openThread(Account& owner, const FollowingModel::Entry& entry)
{
    if (entry.threadId.isEmpty() || entry.channelId.isEmpty()) {
        return;
    }

    if (entry.synthetic) {
        owner.following().ensureThreadsFresh();
        owner.navigation().openPost(entry.threadId);
        return;
    }

    if (!owner.backend()) {
        const auto* channel = owner.storage()->getChannelById(entry.channelId);
        if (channel && channel->postIdToPost.contains(entry.firstUnreadPostId))
            owner.navigation().openPost(entry.firstUnreadPostId);
        else
            owner.navigation().openThread(entry.channelId, entry.threadId);
        return;
    }

    if (entry.resumeState == FollowingModel::ResumeState::AtEnd) {
        owner.navigation().openThread(entry.channelId, entry.threadId);
        return;
    }

    uint64_t resumeAfter = entry.lastViewedAt;
    if (entry.hasLocalProgress()) {
        resumeAfter = entry.readThroughCreateAt;
    }
    const QString fallbackPostId =
        entry.resumeState == FollowingModel::ResumeState::FirstUnread
        ? entry.firstUnreadPostId : QString();

    // Navigation itself is not a read acknowledgement. The thread ChatArea
    // marks it read only when the user has actually reached the newest edge;
    // oversized targets therefore remain unread until their lower edge is seen.
    owner.navigation().openThreadAtLastViewed(
        entry.channelId, entry.threadId, resumeAfter, fallbackPostId, {}, false);
}

void ChannelQuickList::refresh()
{
    if (refreshing_) return;
    QScopedValueRollback<bool> updating(refreshing_, true);
    const auto projection = sources_.projectUnread(unreadFilters_, retainedAccountId_,
        retainedFromFollowing_ && retainedEntry_ ? &*retainedEntry_ : nullptr);
    if (lastUnreadCount_ != projection.count) {
        lastUnreadCount_ = projection.count;
        emit unreadCountChanged(projection.count);
    }
    const QString selectedKey = currentItem()
        ? currentItem()->data(FollowingKeyRole).toString() : QString();
    QSignalBlocker blockSelection(this);
    sources_.reconcile(projection);
    SidebarTreeNode* restore = nullptr;
    for (int i = 0; i < topLevelItemCount(); ++i) {
        auto* item = topLevelItem(i);
        auto* account = sources_.account(item->data(SidebarItem::AccountIdRole).toString());
        if (!account)
            continue;
        const int type = item->data(SidebarItem::ChannelTypeRole).toInt();
        const bool thread = item->data(SidebarItem::KindRole).toInt() == SidebarItem::Thread;
        const auto* channel = account->storage()->getChannelById(
            item->data(SidebarItem::ChannelIdRole).toString());
        auto* user = !thread && type == BackendChannel::directChannel && channel
            ? account->storage()->getUserById(channel->name) : nullptr;
        item->setData(SidebarItem::CustomStatusEmojiRole,
            user ? QVariant::fromValue(UserStatusEmoji::pixmap(
                account->emojiRegistry(), *user, 18, font())) : QVariant());
        if (user) {
            item->setData(Qt::DecorationRole, QIcon(avatarPixmap(user->avatar)));
        } else if (thread) {
            item->setData(Qt::DecorationRole, type == BackendChannel::privateChannel
                ? ChannelIcons::privateChannel() : ChannelIcons::channel());
        } else {
            item->setData(Qt::DecorationRole, type == BackendChannel::directChannel ? QIcon() : ChannelIcons::groupConversation());
        }
        if (!selectedKey.isEmpty() && item->data(SidebarQueueRows::KeyRole).toString() == selectedKey)
            restore = item;
    }
    if (restore) {
        setCurrentItem(restore);
    } else {
        setCurrentItem(nullptr);
        clearSelection();
    }
}

void ChannelQuickList::updateDirectUser(const QString& accountId, const BackendUser& user)
{
    auto* account = sources_.account(accountId);
    if (!account || refreshing_) return;

    BackendChannel* channel = account->storage()->getDirectChannelByUserId(user.id);
    if (!channel) {
        return;
    }

    const auto occurrences = sidebarModel()->channelRows().value({accountId, channel->id});
    auto* item = occurrences.isEmpty() ? nullptr : occurrences.first();
    if (!item) {
        return;
    }

    item->setData(SidebarItem::CustomStatusEmojiRole,
                  UserStatusEmoji::pixmap(
                      account->emojiRegistry(), user, 18, font()));
    item->setData(Qt::DecorationRole, QIcon(avatarPixmap(user.avatar)));
    viewport()->update();
}

} // namespace Mattermost
