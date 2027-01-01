/**
 * @file ChannelQuickList.cpp
 * @brief Followed conversation queue used by the Following sidebar tab.
 */

#include "navigation/ThreadNavigationOptions.h"
#include "ChannelQuickList.h"
#include "ui/ConversationActionsMenu.h"
#include "SidebarUnreadPreview.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "SidebarQueueRows.h"

#include <utility>

#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QShowEvent>
#include <QScrollBar>
#include <QWheelEvent>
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
#include "Settings.h"
#include "channel-tree/FollowingActivationPolicy.h"
#include "channel-tree/FollowingPresentation.h"
#include "channel-tree/FollowingNavigation.h"
#include "channel-tree/SidebarItem.h"
#include "channel-tree/SidebarStatusEmoji.h"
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
               [this](const QString& id, const BackendUser& user) { updateDirectUser(id, user); },
               [this] { viewport()->update(); })
{
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (value > 0 && value == verticalScrollBar()->maximum())
            queueHistoryPage();
    });
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setUniformRowHeights(false);
    setContextMenuPolicy(Qt::CustomContextMenu);
    auto* delegate = new ChannelItemDelegate(this, ACTIVITY_COMPACT);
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
        auto* owner = sources_.account(item->data(SidebarItem::AccountIdRole).toString());
        if (!owner || channelId.isEmpty()) return;
        ConversationActionsMenu::exec(this, viewport()->mapToGlobal(pos), *owner, channelId,
            item->data(SidebarItem::TeamIdRole).toString(), item->data(SidebarItem::ThreadIdRole).toString());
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
    if (sources_.accounts() != accounts) {
        resetHistory();
        if (!rowsActive_) sources_.reconcile({});
    }
    auto* retained = accounts.value(retainedAccountId_);
    if (sources_.account(retainedAccountId_) != retained)
        releaseSelectionRetention();
    sources_.setAccounts(accounts);
    refresh();
}

void ChannelQuickList::setUnreadFilters(const UnreadViewFilters& filters)
{
    if (unreadFilters_.following == filters.following
        && unreadFilters_.showDirect() == filters.showDirect()
        && unreadFilters_.favorites == filters.favorites
        && unreadFilters_.channels == filters.channels
        && unreadFilters_.muted == filters.muted) {
        return;
    }
    releaseSelectionRetention();
    unreadFilters_ = filters;
    resetHistory();
    refresh();
}

void ChannelQuickList::markAllRead(std::function<void(bool)> completed)
{
    if (sources_.markingRead()) return;
    releaseSelectionRetention();
    sources_.markAllRead(unreadFilters_, std::move(completed));
}

void ChannelQuickList::resetHistory()
{
    pageQueued_ = false;
    if (!historyExpanded_)
        return;
    historyExpanded_ = false;
    extraDirect_ = 0;
    for (auto* account : sources_.accounts())
        account->following().clearOlderThreads();
    refresh();
    scrollToTop();
}

void ChannelQuickList::queueHistoryPage()
{
    if (refreshing_ || pageQueued_ || !isVisible()
        || verticalScrollBar()->value() != verticalScrollBar()->maximum())
        return;
    pageQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        if (!pageQueued_)
            return;
        pageQueued_ = false;
        // The view can recompute its range between the input event and this callback.
        if (!isVisible())
            return;
        if (unreadFilters_.following) {
            historyExpanded_ = true;
            for (auto* account : sources_.accounts())
                account->following().loadOlderThreads();
        }
        if (unreadFilters_.showDirect() && moreDirect_) {
            historyExpanded_ = true;
            extraDirect_ += 25;
            refresh();
        }
    });
}

void ChannelQuickList::wheelEvent(QWheelEvent* event)
{
    SidebarTreeView::wheelEvent(event);
    // Short lists and pages containing only duplicates may have no range change.
    if (event->angleDelta().y() < 0 || event->pixelDelta().y() < 0)
        queueHistoryPage();
}

void ChannelQuickList::keyPressEvent(QKeyEvent* event)
{
    if (event && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        activateItem(currentItem());
        event->accept();
        return;
    }
    SidebarTreeView::keyPressEvent(event);
    if (event->key() == Qt::Key_End) {
        // Selecting the last row can leave the scrollbar short of its maximum
        // while Qt is laying out variable-height rows.
        scrollToBottom();
        queueHistoryPage();
    } else if (event->key() == Qt::Key_Down || event->key() == Qt::Key_PageDown) {
        queueHistoryPage();
    }
}

const FollowingModel::Entry* ChannelQuickList::retainedFor(
    const QString& accountId, const QString& channel, const QString& thread) const
{
    if (unreadFilters_.following && !thread.isEmpty()) {
        if (auto* owner = sources_.account(accountId)) {
            const auto& history = owner->following().olderThreads();
            const auto it = history.constFind(thread);
            if (it != history.cend() && it->channelId == channel)
                return &it.value();
        }
    }
    if (retainedEntry_ && retainedAccountId_ == accountId
        && retainedEntry_->channelId == channel && retainedEntry_->threadId == thread)
        return &*retainedEntry_;
    return nullptr;
}

bool ChannelQuickList::openItemInTab(SidebarTreeNode* clickedItem)
{
    if (!clickedItem || refreshing_) return false;
    const auto accountId = clickedItem->data(SidebarItem::AccountIdRole).toString();
    auto* account = sources_.account(accountId);
    const auto channel = clickedItem->data(SidebarItem::ChannelIdRole).toString();
    const auto thread = clickedItem->data(SidebarItem::ThreadIdRole).toString();
    if (!account || channel.isEmpty()) return false;
    auto& navigation = account->navigation();
    if (thread.isEmpty()) return navigation.openChannelInTab(channel);
    const auto* entry = account->following().findEntry(channel, thread);
    if (!entry) entry = retainedFor(accountId, channel, thread);
    if (entry) {
        return entry->synthetic ? navigation.openPostInTab(thread)
                                : navigation.openThreadInTab(channel, thread);
    }
    return false;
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

    if (event && event->button() == Qt::MiddleButton && pressedItem
        && ((!pressedItem->data(SidebarItem::ThreadIdRole).toString().isEmpty()
             && !ThreadNavigation::middleClick()) || openItemInTab(pressedItem))) {
        event->accept();
        return;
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

bool ChannelQuickList::activateItem(SidebarTreeNode* current)
{
    if (refreshing_ || !current) return false;
    const QString accountId = current->data(SidebarItem::AccountIdRole).toString();
    Backend* owner = sources_.backend(accountId);
    auto* account = sources_.account(accountId);
    if (!account) return false;
    auto* model = &account->following();
    const QString key = current->data(FollowingKeyRole).toString();
    const bool repeatedActivation =
        !key.isEmpty() && lastActivatedKey_ == key;
    if (retainedKey_ != key || retainedAccountId_ != accountId) {
        retainedEntry_.reset();
        retainedFromFollowing_ = false;
    }
    retainedKey_ = key;
    retainedAccountId_ = accountId;

    const QString channelId = current->data(SidebarItem::ChannelIdRole).toString();
    const QString threadId = current->data(SidebarItem::ThreadIdRole).toString();
    // Priority entries remain navigable even when Following is filtered out.
    const FollowingModel::Entry* modelEntry = model->findEntry(channelId, threadId);
    if (modelEntry && !unreadFilters_.following
        && !(modelEntry->requiresAttention()
            && attentionMuteAllowsEntry(modelEntry->muted,
                                        modelEntry->isThread() && !modelEntry->synthetic)))
        modelEntry = nullptr;
    if (modelEntry) {
        retainedEntry_ = *modelEntry;
        retainedFromFollowing_ = true;
    }

    // Read favorites and direct conversations open without an unread cursor.
    if (!modelEntry && threadId.isEmpty()
        && !current->data(SidebarItem::UnreadRole).toBool()) {
        retainedEntry_.reset();
        retainedFromFollowing_ = false;
        lastActivatedKey_ = key;
        return account->navigation().openChannel(channelId);
    }

    const auto* entry = modelEntry ? modelEntry : retainedFor(accountId, channelId, threadId);
    // Public/private unread channels are projections of ConversationsManager,
    // not synthetic FollowingModel entries. Keep an ephemeral selection
    // snapshot for click stability, without creating a second read cursor.
    if (!entry && threadId.isEmpty()
        && (unreadFilters_.channels || unreadFilters_.muted || unreadFilters_.favorites)) {
        BackendChannel* channel = account->storage()->getChannelById(channelId);
        auto& sidebar = account->conversations();
        const bool favoriteUnread = channel && unreadFilters_.favorites
            && sidebar.activityFavorite(*channel, unreadFilters_.muted)
                == ConversationsManager::ActivityFavorite::Unread;
        if (favoriteUnread || (channel && includeChannelInUnread(
                channel->type == BackendChannel::publicChannel
                    || channel->type == BackendChannel::privateChannel,
                sidebar.isChannelTracked(channelId),
                sidebar.isChannelUnread(*channel),
                sidebar.isChannelMuted(*channel), unreadFilters_))) {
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
        return false;
    }

    BackendChannel* channel = account->storage()->getChannelById(channelId);
    if (!channel && !(entry->isThread() && entry->synthetic)) return false;
    lastActivatedKey_ = key;

    if (entry->isThread()) {
        openFollowingThread(*account, *entry);
        return true;
    }

    auto* page = pageHost_ ? pageHost_->currentPage() : nullptr;
    const BackendChannel* currentChannel = page && page->account() == account
        ? &page->getChannel() : nullptr;
    if (shouldPreserveRepeatedConversationActivation(
            entry->isThread(),
            entry->channelId,
            currentChannel ? currentChannel->id : QString(),
            repeatedActivation)) {
        if (owner && entry->requiresAttention())
            emit conversationAttentionReactivated(channelId, owner);
        return account->navigation().openChannel(channelId);
    }

    const QPointer<ChannelQuickList> guard(this);
    openFollowingConversation(*account, owner, *entry, modelEntry != nullptr,
        currentChannel ? currentChannel->id : QString(),
        [guard, accountId, key, session = QPointer<Backend>(owner)] {
            return guard && session && guard->sources_.account(accountId)
                && guard->sources_.backend(accountId) == session.data()
                && guard->retainedKey_ == key && guard->lastActivatedKey_ == key;
        });
    return true;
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

void ChannelQuickList::setRowsActive(bool active)
{
    rowsActive_ = active;
    if (active && rowsDirty_) refresh();
}

void ChannelQuickList::refresh()
{
    if (refreshing_) {
        if (!refreshDeferred_) {
            refreshDeferred_ = true;
            QMetaObject::invokeMethod(this, [this] {
                refreshDeferred_ = false;
                refresh();
            }, Qt::QueuedConnection);
        }
        return;
    }
    QScopedValueRollback<bool> updating(refreshing_, true);
    const bool includeRows = rowsActive_;
    rowsDirty_ = !includeRows;
    const auto projection = sources_.projectUnread(unreadFilters_, retainedAccountId_,
        retainedFromFollowing_ && retainedEntry_ ? &*retainedEntry_ : nullptr, includeRows, extraDirect_);
    if (lastAttentionCount_ != projection.attentionCount) {
        lastAttentionCount_ = projection.attentionCount;
        emit attentionCountChanged(projection.attentionCount);
    }
    if (lastUnreadCount_ != projection.count) {
        lastUnreadCount_ = projection.count;
        emit unreadCountChanged(projection.count);
    }
    // Keep badges synchronous. Coalesce all inactive row changes until
    // the next activation, before the sidebar applies its search filter.
    if (!includeRows) return;
    moreDirect_ = projection.moreDirect;
    const QString selectedKey = currentItem()
        ? currentItem()->data(FollowingKeyRole).toString() : QString();
    QSignalBlocker blockSelection(this);
    const QPersistentModelIndex anchor = historyExpanded_ && verticalScrollBar()->value() > 0
        ? indexAt(QPoint(1, 0)) : QModelIndex();
    const int offset = anchor.isValid() ? visualRect(anchor).top() : 0;
    sources_.reconcile(projection);
    SidebarTreeNode* restore = nullptr;
    for (int i = 0; i < topLevelItemCount(); ++i) {
        auto* item = topLevelItem(i);
        auto* account = sources_.account(item->data(SidebarItem::AccountIdRole).toString());
        if (!account)
            continue;
        const int type = item->data(SidebarItem::ChannelTypeRole).toInt();
        const bool thread = item->data(SidebarItem::KindRole).toInt() == SidebarItem::Thread;
        auto* user = !thread && type == BackendChannel::directChannel
            ? account->storage()->getUserById(item->data(SidebarItem::UserIdRole).toString()) : nullptr;
        setSidebarStatusEmoji(*item, &account->emojiRegistry(), user, font());
        if (user) {
            AvatarService::forAccount(*account)->ensureAvatar(*user);
            const QPixmap pixmap = avatarPixmap(user->avatar);
            if (!pixmap.isNull() || user->avatar.isNull())
                item->setData(Qt::DecorationRole, QIcon(pixmap));
        } else if (thread) {
            item->setData(Qt::DecorationRole, type == BackendChannel::privateChannel
                ? ChannelIcons::privateChannel() : ChannelIcons::channel());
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
    if (anchor.isValid()) {
        scrollTo(anchor, QAbstractItemView::PositionAtTop);
        if (verticalScrollMode() == QAbstractItemView::ScrollPerPixel)
            verticalScrollBar()->setValue(verticalScrollBar()->value() - offset);
    }
}

void ChannelQuickList::updateDirectUser(const QString& accountId, const BackendUser& user)
{
    auto* account = sources_.account(accountId);
    if (!account || refreshing_ || rowsDirty_) return;

    BackendChannel* channel = account->storage()->getDirectChannelByUserId(user.id);
    if (!channel) {
        return;
    }

    const auto occurrences = sidebarModel()->channelRows().value({accountId, channel->id});
    auto* item = occurrences.isEmpty() ? nullptr : occurrences.first();
    if (!item) {
        return;
    }

    setSidebarStatusEmoji(*item, &account->emojiRegistry(), &user, font());
    const QPixmap pixmap = avatarPixmap(user.avatar);
    if (!pixmap.isNull() || user.avatar.isNull())
        item->setData(Qt::DecorationRole, QIcon(pixmap));
    viewport()->update();
}

} // namespace Mattermost
