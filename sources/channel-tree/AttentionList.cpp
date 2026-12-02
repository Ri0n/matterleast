/**
 * @file AttentionList.cpp
 * @brief Personal attention projection of the shared Following model.
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 */

#include "AttentionList.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "SidebarQueueRows.h"

#include <utility>

#include <QFont>
#include <QHeaderView>
#include <QIcon>
#include <QMouseEvent>
#include <QPointer>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QTimer>
#include <QVector>

#include "backend/Backend.h"
#include "backend/ChannelUnreadPostSelection.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "ui/UserStatusEmoji.h"
#include "channel-tree/FollowingActivationPolicy.h"
#include "channel-tree/FollowingNavigation.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ChannelPageHost.h"
#include "chat-area/ChatArea.h"

namespace Mattermost {
namespace {

constexpr int SelectionSettleDelayMs = 180;

} // namespace

AttentionList::AttentionList(QWidget* parent)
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
    setItemDelegate(new ChannelItemDelegate(this));
    header()->setSectionResizeMode(0, QHeaderView::Stretch);

    selectionRefreshTimer_ = new QTimer(this);
    selectionRefreshTimer_->setSingleShot(true);
    selectionRefreshTimer_->setInterval(SelectionSettleDelayMs);
    connect(selectionRefreshTimer_, &QTimer::timeout, this, [this] {
        selectionRefreshTimer_->stop();
        refresh();
    });

    connect(this, &SidebarTreeView::currentItemChanged, this,
            [this](SidebarTreeNode* current, SidebarTreeNode*) {
        if (refreshing_ || !current) {
            return;
        }

        // Change the navigation cursor immediately, but keep the old geometry
        // stable for a fraction of a second. Any synchronous/asynchronous model
        // updates caused by activation are coalesced by refresh() while the
        // settle timer is active.
        retainSelection(current);
        selectionRefreshTimer_->start();
        activateItem(current);
    });
}

void AttentionList::setPageHost(ChannelPageHost& host)
{
    pageHost_ = &host;
}

void AttentionList::initialize(Account& account)
{
    setAccounts({{account.id(), &account}});
}

void AttentionList::setAccountManager(AccountManager& manager)
{
    _accountManager = &manager;
}

void AttentionList::setAccounts(const SidebarQueueSources::Accounts& accounts)
{
    auto* retained = accounts.value(retainedAccountId_);
    if (sources_.account(retainedAccountId_) != retained) {
        retainedEntry_.reset();
        retainedAccountId_.clear();
        lastActivatedKey_.clear();
    }
    selectionRefreshTimer_->stop();
    sources_.setAccounts(accounts);
    refresh();
}

void AttentionList::mousePressEvent(QMouseEvent* event)
{
    // A secondary click must not move the attention cursor or open a chat.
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

    const QString accountId = pressedItem
        ? pressedItem->data(SidebarItem::AccountIdRole).toString() : QString();
    auto* account = sources_.account(accountId);
    if (event && event->button() == Qt::MiddleButton && pressedItem && account) {
        auto* model = &account->following();
        const QString channelId =
            pressedItem->data(SidebarItem::ChannelIdRole).toString();
        const QString threadId =
            pressedItem->data(SidebarItem::ThreadIdRole).toString();
        const FollowingModel::Entry* entry =
            model->findEntry(channelId, threadId);
        if (!entry && retainedEntry_ && retainedAccountId_ == accountId
            && retainedEntry_->channelId == channelId
            && retainedEntry_->threadId == threadId) {
            entry = &*retainedEntry_;
        }
        if (entry) {
            auto& navigation = account->navigation();
            if (entry->isThread()) {
                if (entry->synthetic) {
                    navigation.openPostInTab(entry->threadId);
                } else {
                    navigation.openThreadInTab(entry->channelId, entry->threadId);
                }
            } else {
                navigation.openChannelInTab(entry->channelId);
            }
            event->accept();
            return;
        }
    }

    const bool repeatActivation =
        event && event->button() == Qt::LeftButton
        && pressedItem && pressedItem == currentItem();
    SidebarTreeView::mousePressEvent(event);
    if (repeatActivation && pressedItem == currentItem()) {
        activateItem(pressedItem);
    }
}

void AttentionList::mouseReleaseEvent(QMouseEvent* event)
{
    if (event && event->button() == Qt::RightButton) {
        event->accept();
        return;
    }
    SidebarTreeView::mouseReleaseEvent(event);
}

void AttentionList::retainSelection(SidebarTreeNode* item)
{
    retainedEntry_.reset();
    retainedAccountId_ = item ? item->data(SidebarItem::AccountIdRole).toString() : QString();
    auto* account = item ? sources_.account(retainedAccountId_) : nullptr;
    if (!account) return;
    const QString channelId = item->data(SidebarItem::ChannelIdRole).toString();
    const QString threadId = item->data(SidebarItem::ThreadIdRole).toString();
    if (const auto* entry = account->following().findEntry(channelId, threadId)) {
        retainedEntry_ = *entry;
    }
}

void AttentionList::releaseSelectionRetention()
{
    retainedEntry_.reset();
    retainedAccountId_.clear();
    lastActivatedKey_.clear();
    {
        const QSignalBlocker blocker(this);
        setCurrentItem(nullptr);
        clearSelection();
    }

    // External navigation should have the same visual stability as selecting a
    // neighbouring Attention row: clear selection immediately, compact later.
    selectionRefreshTimer_->start();
}

void AttentionList::refreshThreads()
{
    sources_.refreshThreads();
}

void AttentionList::activateItem(SidebarTreeNode* item)
{
    if (refreshing_ || !item) return;
    const QString accountId = item->data(SidebarItem::AccountIdRole).toString();
    Backend* owner = sources_.backend(accountId);
    auto* account = sources_.account(accountId);
    if (!account) return;
    auto* model = &account->following();
    const QPointer<Backend> sourceGuard(owner);

    const QString channelId = item->data(SidebarItem::ChannelIdRole).toString();
    const QString threadId = item->data(SidebarItem::ThreadIdRole).toString();
    if (channelId.isEmpty()) {
        return;
    }

    const FollowingModel::Entry* entry = model->findEntry(channelId, threadId);
    const QString key = entry ? SidebarQueueSources::key(accountId, SidebarQueueSources::entryKey(*entry)) : QString();
    const bool repeatedActivation =
        !key.isEmpty() && lastActivatedKey_ == key;
    if (!entry) {
        // The row can outlive its attention entry, but its old cursor cannot.
        if (!retainedEntry_ || retainedAccountId_ != accountId
            || retainedEntry_->channelId != channelId
            || retainedEntry_->threadId != threadId) {
            return;
        }

        if (retainedEntry_->isThread()) {
            if (retainedEntry_->synthetic) {
                model->ensureThreadsFresh();
                account->navigation().openPost(threadId);
            } else {
                account->navigation().openThread(channelId, threadId);
            }
        } else {
            account->navigation().openChannel(channelId);
        }
        return;
    }

    lastActivatedKey_ = key;

    if (entry->isThread()) {
        openThread(*account, *entry);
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
        // Keep the exact viewport on a repeated click, but still animate
        // unread root posts that are already visible in this conversation.
        if (owner) emit conversationAttentionReactivated(channelId, owner);
        account->navigation().openChannel(channelId);
        return;
    }

    BackendChannel* channel = account->storage()->getChannelById(channelId);
    if (!channel) {
        if (owner) emit channelSelected(channelId, owner);
        return;
    }

    const bool rootsOnly = account->conversations().usesRootUnreadCounts(*channel);
    // A conversation entry is not a thread entry. A cached FirstUnread cursor
    // can survive a read-mode change and must never send a root-only DM/GM into
    // an old reply's thread (openPost automatically follows root_id).
    const auto validCachedTarget = [channel, rootsOnly](const QString& postId) {
        const BackendPost* post = channel->postIdToPost.value(postId, nullptr);
        return isConversationTargetCompatible(rootsOnly, post != nullptr,
                                              post ? post->root_id : QString());
    };

    if (entry->resumeState == FollowingModel::ResumeState::FirstUnread
        && !entry->firstUnreadPostId.isEmpty()
        && validCachedTarget(entry->firstUnreadPostId)) {
        account->navigation().openPost(entry->firstUnreadPostId);
        return;
    }

    // A normal new root DM may have no FirstUnread cursor yet, and Mattermost's
    // /posts/unread short window may contain only older thread replies. The
    // realtime root is already cached: use that concrete post identity so
    // opening Attention also produces the standard background highlight.
    if (rootsOnly) {
        auto& sidebar = account->conversations();
        const QString cachedRoot = firstCachedUnreadRootPostId(
            *channel, sidebar.channelLastViewedTime(channelId),
            entry->readThroughCreateAt, entry->readThroughPostId);
        if (!cachedRoot.isEmpty()) {
            account->navigation().openPost(cachedRoot);
            return;
        }
    }

    if (!owner || entry->resumeState == FollowingModel::ResumeState::AtEnd) {
        account->navigation().openChannel(channelId);
        return;
    }

    QPointer<AttentionList> guard(this);
    const auto request = account->navigation().beginNavigation();
    owner->retrieveChannelUnreadPost(*channel,
        [guard, sourceGuard, accountId, channelId, rootsOnly, request](const QString& postId) {
            if (!guard || !sourceGuard || !guard->retainedEntry_
                || guard->sources_.backend(accountId) != sourceGuard.data()
                || !guard->sources_.account(accountId)
                || guard->retainedAccountId_ != accountId
                || !guard->sources_.account(accountId)->navigation().isNavigationCurrent(request)
                || guard->retainedEntry_->channelId != channelId
                || !guard->retainedEntry_->threadId.isEmpty()) {
                return;
            }

            const FollowingModel::Entry* current = guard->sources_.account(accountId)->following().findEntry(channelId);
            if (!current || current->resumeState == FollowingModel::ResumeState::AtEnd) {
                guard->sources_.account(accountId)->navigation().openChannel(channelId);
                return;
            }
            BackendChannel* currentChannel =
                sourceGuard->getStorage().getChannelById(channelId);
            const bool currentRootsOnly = currentChannel
                && guard->sources_.account(accountId)->conversations()
                       .usesRootUnreadCounts(*currentChannel);
            if (current->resumeState == FollowingModel::ResumeState::FirstUnread
                && !current->firstUnreadPostId.isEmpty()) {
                const BackendPost* cached = currentChannel
                    ? currentChannel->postIdToPost.value(current->firstUnreadPostId, nullptr)
                    : nullptr;
                if (isConversationTargetCompatible(
                        currentRootsOnly, cached != nullptr,
                        cached ? cached->root_id : QString())) {
                    guard->sources_.account(accountId)->navigation().openPost(
                        current->firstUnreadPostId);
                    return;
                }
            }

            // A CRT mode change while the HTTP request was in flight must
            // not turn an unfiltered legacy reply into a parent DM jump.
            const BackendPost* cachedTarget = currentChannel
                ? currentChannel->postIdToPost.value(postId, nullptr) : nullptr;
            const bool verifiedRoot = rootsOnly
                || isConversationTargetCompatible(currentRootsOnly,
                                                  cachedTarget != nullptr,
                                                  cachedTarget
                                                      ? cachedTarget->root_id : QString());
            if (!postId.isEmpty() && currentChannel && verifiedRoot
                && !isStaleConversationResumeTarget(*current, *currentChannel, postId)) {
                guard->sources_.account(accountId)->navigation().openPost(postId);
            } else {
                // A new root can arrive while the server fallback is running.
                // Prefer that concrete unread identity to a generic channel
                // activation, but never resurrect an older read boundary.
                QString cachedRoot;
                if (currentChannel && currentRootsOnly) {
                    auto& sidebar = guard->sources_.account(accountId)->conversations();
                    cachedRoot = firstCachedUnreadRootPostId(
                        *currentChannel, sidebar.channelLastViewedTime(channelId),
                        current->readThroughCreateAt, current->readThroughPostId);
                }
                if (!cachedRoot.isEmpty()) {
                    guard->sources_.account(accountId)->navigation().openPost(cachedRoot);
                } else {
                    // No verified root target. Keep the channel-level fallback:
                    // following an unrelated thread reply would be incorrect.
                    guard->sources_.account(accountId)->navigation().openChannel(channelId);
                }
            }
        }, rootsOnly);
}

void AttentionList::openThread(Account& owner, const FollowingModel::Entry& entry)
{
    if (entry.threadId.isEmpty()) {
        return;
    }

    if (entry.synthetic) {
        // A click is navigation only. Keep the temporary mention until the
        // target is actually read; channel/thread viewport acknowledgement will
        // reconcile the shared Following model afterwards.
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

    // Attention is a navigation request, not proof that the message was read.
    // Read acknowledgement comes from the thread viewport when its real newest
    // edge has been consumed, preserving the lower-edge rule for tall messages.
    owner.navigation().openThreadAtLastViewed(
        entry.channelId, entry.threadId, resumeAfter, fallbackPostId, {}, false);
}

void AttentionList::updateDirectUser(const QString& accountId, const BackendUser& user)
{
    auto* owner = sources_.account(accountId);
    if (!owner || refreshing_) return;
    const auto* channel = owner->storage()->getDirectChannelByUserId(user.id);
    if (!channel) return;
    for (int i = 0; i < topLevelItemCount(); ++i) {
        auto* item = topLevelItem(i);
        if (item->data(SidebarItem::AccountIdRole).toString() != accountId
            || item->data(SidebarItem::KindRole).toInt() != SidebarItem::Channel
            || item->data(SidebarItem::IdRole).toString() != channel->id)
            continue;
        item->setData(SidebarItem::CustomStatusEmojiRole,
                      UserStatusEmoji::pixmap(owner->emojiRegistry(), user, 18, font()));
        item->setData(Qt::DecorationRole, QIcon(avatarPixmap(user.avatar)));
    }
}

void AttentionList::refresh()
{
    if (refreshing_) return;
    QScopedValueRollback<bool> updating(refreshing_, true);
    const auto projection = sources_.projectAttention(retainedAccountId_,
        retainedEntry_ ? &*retainedEntry_ : nullptr);
    if (lastAttentionCount_ != static_cast<int>(projection.count)) {
        lastAttentionCount_ = static_cast<int>(projection.count);
        emit attentionCountChanged(projection.count);
    }

    // The settle period protects geometry, not the semantic attention count.
    if (selectionRefreshTimer_->isActive()) {
        bool obsoleteRows = false;
        for (int i = 0; i < topLevelItemCount(); ++i)
            if (!sources_.account(topLevelItem(i)->data(SidebarItem::AccountIdRole).toString())) {
                obsoleteRows = true;
                break;
            }
        if (!obsoleteRows) return;
        selectionRefreshTimer_->stop();
    }
    const QString selectedKey = retainedEntry_
        ? SidebarQueueSources::key(retainedAccountId_, SidebarQueueSources::entryKey(*retainedEntry_)) : QString();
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
        QFont rowFont = font();
        rowFont.setBold(item->data(SidebarItem::UnreadRole).toBool());
        rowFont.setUnderline(item->data(SidebarItem::UrgentRole).toBool());
        item->setData(Qt::FontRole, rowFont);
        const auto* channel = account->storage()->getChannelById(
            item->data(SidebarItem::ChannelIdRole).toString());
        auto* user = !thread && type == BackendChannel::directChannel && channel
            ? account->storage()->getUserById(channel->name) : nullptr;
        item->setData(SidebarItem::CustomStatusEmojiRole,
            user ? QVariant::fromValue(UserStatusEmoji::pixmap(
                account->emojiRegistry(), *user, 18, font())) : QVariant());
        if (user) {
            item->setData(Qt::DecorationRole, QIcon(avatarPixmap(user->avatar)));
            if (account->avatars())
                account->avatars()->ensureAvatar(*user);
        } else if (thread) {
            item->setData(Qt::DecorationRole, ChannelIcons::thread());
        } else {
            item->setData(Qt::DecorationRole, ChannelIcons::conversation(type));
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

} // namespace Mattermost
