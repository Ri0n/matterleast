/**
 * @file AttentionList.cpp
 * @brief Personal attention projection of the shared Following model.
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 */

#include "AttentionList.h"
#include "SidebarUnreadPreview.h"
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
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelItemDelegate.h"
#include "channel-tree/SidebarStatusEmoji.h"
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
               [this](const QString& id, const BackendUser& user) { updateDirectUser(id, user); },
               [this] { viewport()->update(); })
{
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setUniformRowHeights(true);
    auto* delegate = new ChannelItemDelegate(this);
    delegate->conversationPreview = [this](const QModelIndex& index) {
        return sidebarConversationPreview(sources_.account(index.data(SidebarItem::AccountIdRole).toString()),
                                    index.data(SidebarItem::ChannelIdRole).toString(),
                                    index.data(SidebarItem::ThreadIdRole).toString());
    };
    delegate->previewEmojiRegistry = [this](const QModelIndex& index) -> EmojiRegistry* {
        auto* account = sources_.account(index.data(SidebarItem::AccountIdRole).toString());
        return account ? &account->emojiRegistry() : nullptr;
    };
    setItemDelegate(delegate);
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
        openFollowingThread(*account, *entry);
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

    const QPointer<AttentionList> guard(this);
    openFollowingConversation(*account, owner, *entry, true,
        currentChannel ? currentChannel->id : QString(),
        [guard, accountId, channelId, session = QPointer<Backend>(owner)] {
            return guard && session && guard->retainedEntry_
                && guard->sources_.account(accountId)
                && guard->sources_.backend(accountId) == session.data()
                && guard->retainedAccountId_ == accountId
                && guard->retainedEntry_->channelId == channelId
                && guard->retainedEntry_->threadId.isEmpty();
        });
}

void AttentionList::updateDirectUser(const QString& accountId, const BackendUser& user)
{
    auto* owner = sources_.account(accountId);
    if (!owner || refreshing_) return;
    const auto* channel = owner->storage()->getDirectChannelByUserId(user.id);
    if (!channel) return;
    const auto emoji = sidebarStatusEmoji(&owner->emojiRegistry(), &user, font());
    for (int i = 0; i < topLevelItemCount(); ++i) {
        auto* item = topLevelItem(i);
        if (item->data(SidebarItem::AccountIdRole).toString() != accountId
            || item->data(SidebarItem::KindRole).toInt() != SidebarItem::Channel
            || item->data(SidebarItem::IdRole).toString() != channel->id)
            continue;
        setSidebarStatusEmoji(*item, emoji);
        const QPixmap pixmap = avatarPixmap(user.avatar);
        if (!pixmap.isNull() || user.avatar.isNull())
            item->setData(Qt::DecorationRole, QIcon(pixmap));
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
        auto* user = !thread && type == BackendChannel::directChannel
            ? account->storage()->getUserById(item->data(SidebarItem::UserIdRole).toString()) : nullptr;
        setSidebarStatusEmoji(*item, &account->emojiRegistry(), user, font());
        if (user) {
            const QPixmap pixmap = avatarPixmap(user->avatar);
            if (!pixmap.isNull() || user->avatar.isNull())
                item->setData(Qt::DecorationRole, QIcon(pixmap));
            AvatarService::forAccount(*account)->ensureAvatar(*user);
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
