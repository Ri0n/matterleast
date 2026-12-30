#include "ChannelTree.h"
#include "navigation/ThreadNavigationOptions.h"
#include "ChannelItemDelegate.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QStyleOptionViewItem>
#include <QTimer>

#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendUser.h"
#include "backend/types/BackendChannel.h"
#include "chat-area/ChatArea.h"
#include "navigation/AppNavigationService.h"

namespace Mattermost {

void ChannelTree::refreshCurrentChannelReadState(SidebarTreeNode* item)
{
    if (!item || item->data(ItemKindRole).toInt() != ChannelItemKind) {
        return;
    }

    const QString channelId = item->data(ItemIdRole).toString();
    ChatArea* page = getCurrentPage();
    if (!page || page->getChannel().id != channelId)
        return;
    auto* account = accountForId(item->data(ItemAccountIdRole).toString());
    if (!account || page->account() != account)
        return;

    // Selection/presentation is only a trigger to inspect the concrete viewport.
    // ChatLogWidget remains the sole owner of the lower-edge read rule and may
    // legitimately decide that nothing new has been read.
    page->refreshReadState();
}

void ChannelTree::currentChanged(const QModelIndex& current, const QModelIndex& previous)
{
    SidebarTreeView::currentChanged(current, previous);

    // Sidebar rebuilds are programmatic and must never affect read progress.
    if (renderingSidebar || !current.isValid()) {
        return;
    }

    SidebarTreeNode* item = itemFromIndex(current);
    if (!item || item->data(ItemKindRole).toInt() != ChannelItemKind) {
        return;
    }

    const QString channelId = item->data(ItemIdRole).toString();
    const QString accountId = item->data(ItemAccountIdRole).toString();
    if (channelId.isEmpty()) {
        return;
    }

    // A normal sidebar selection is navigation to the conversation itself, not
    // a semantic "first unread" command. The sparse channel controller therefore
    // opens its newest page at the bottom. Attention/permalink navigation owns
    // explicit unread/target positioning separately and installs a navigation
    // lock before its context is materialized.

    // currentItemChanged activates/materializes the ChatArea. Defer the viewport
    // re-check until that synchronous navigation path has completed, and resolve
    // the item again so category/sidebar rebuilds cannot leave a stale pointer.
    QTimer::singleShot(0, this, [this, accountId, channelId] {
        SidebarTreeNode* currentItemPtr = currentItem();
        if (!currentItemPtr
            || currentItemPtr->data(ItemKindRole).toInt() != ChannelItemKind
            || currentItemPtr->data(ItemIdRole).toString() != channelId
            || currentItemPtr->data(ItemAccountIdRole).toString() != accountId) {
            return;
        }
        refreshCurrentChannelReadState(currentItemPtr);
    });
}

bool ChannelTree::openItemInTab(SidebarTreeNode* clickedItem)
{
    if (!clickedItem) return false;
    auto* account = accountForId(clickedItem->data(ItemAccountIdRole).toString());
    if (!account) return false;
    const int kind = clickedItem->data(ItemKindRole).toInt();
    QString channelId;
    if (kind == SidebarItem::Thread)
        return account->navigation().openThreadInTab(clickedItem->data(SidebarItem::ChannelIdRole).toString(),
                                                     clickedItem->data(SidebarItem::ThreadIdRole).toString());
    if (kind == ChannelItemKind) {
        channelId = clickedItem->data(ItemIdRole).toString();
    } else if (kind == VirtualDestinationItemKind
               && clickedItem->data(ItemDestinationRole).toInt() == SidebarItem::PersonalDestination) {
        channelId = clickedItem->data(ItemChannelIdRole).toString();
        if (channelId.isEmpty() && account->storage()->loginUser) {
            if (auto* personal = account->storage()->getDirectChannelByUserId(account->storage()->loginUser->id))
                channelId = personal->id;
        }
    }
    if (channelId.isEmpty()) return false;
    return accountVisible(account->id()) && account->navigation().openChannelInTab(channelId);
}

QModelIndex ChannelTree::threadBranchAt(const QPoint& point) const
{
    const auto index = indexAt(point);
    const int kind = index.data(ItemKindRole).toInt();
    if (kind == SidebarItem::ThreadBranch
        || (kind == SidebarItem::Thread && _channelDelegate->threadGutter(visualRect(index)).contains(point)))
        return index.parent();
    return {};
}

void ChannelTree::mousePressEvent(QMouseEvent* event)
{
    if (!event) {
        return;
    }
    // A secondary click requests the context menu for the pointed row.
    // SidebarTreeView's default press handling would select/activate it first,
    // making "Open in new tab" operate on an already-open conversation.
    // Qt still delivers the independent context-menu event.
    if (event->button() == Qt::RightButton) {
        event->accept();
        return;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint eventPos = event->position().toPoint();
#else
    const QPoint eventPos = event->pos();
#endif

    if (threadMode_ && event->button() == Qt::LeftButton && !renderingSidebar && !sidebarDragActive) {
        branchPress_ = threadBranchAt(eventPos);
        if (branchPress_.isValid()) {
            event->accept();
            return;
        }
    }
    if (!renderingSidebar && event->button() == Qt::MiddleButton) {
        SidebarTreeNode* clickedItem = itemAt(eventPos);
        if ((threadMode_ && clickedItem && clickedItem->data(ItemKindRole).toInt() == SidebarItem::Thread
             && !ThreadNavigation::middleClick()) || openItemInTab(clickedItem)) {
            event->accept();
            return;
        }
    }

    auto index = indexAt(eventPos);
    if (!index.isValid())
        index = indexAt(QPoint(viewport()->width() / 2, eventPos.y()));
    clearHighlight();
    categoryPress = QModelIndex();
    if (SidebarItem::isCategory(index.data(ItemKindRole).toInt())) {
        if (event->button() == Qt::LeftButton && !renderingSidebar && !sidebarDragActive) {
            categoryPress = index;
            categoryPressY = eventPos.y();
        }
        event->accept();
        return;
    }
    setFocus(Qt::MouseFocusReason);

    SidebarTreeNode* previousItem = currentItem();
    SidebarTreeView::mousePressEvent(event);

    // currentChanged() handles normal navigation. A click on the already-current
    // row has no current-index transition, but can still repair a stale stacked-
    // page mismatch. Re-present it and then re-evaluate the resulting viewport;
    // neither action acknowledges read state by itself.
    if (!renderingSidebar && previousItem && previousItem == currentItem()) {
        SidebarTreeNode* clickedItem = itemAt(eventPos);
        if (clickedItem == previousItem
            && (clickedItem->data(ItemKindRole).toInt() == ChannelItemKind
                || (threadMode_ && clickedItem->data(ItemKindRole).toInt() == SidebarItem::Thread))) {
            activateChannelItem(clickedItem);
            refreshCurrentChannelReadState(clickedItem);
        }
    }
}

void ChannelTree::mouseMoveEvent(QMouseEvent* event)
{
    if (sidebarDragActive) {
        updateInternalDragPointer(event->pos());
        event->accept();
        return;
    }

    const auto row = indexAt(event->pos());
    if (threadMode_) {
        const int kind = row.data(ItemKindRole).toInt();
        const bool folded = kind == SidebarItem::ThreadBranch;
        QModelIndex branch;
        if (folded || kind == SidebarItem::Thread) {
            auto gutter = _channelDelegate->threadGutter(visualRect(row));
            if (folded) gutter.adjust(0, 0, 16, 0);
            if (gutter.contains(event->pos())) branch = row.parent();
        }
        _channelDelegate->setBranchHover(branch);
        if (folded || branch.isValid()) viewport()->setCursor(Qt::PointingHandCursor);
        else viewport()->unsetCursor();
        if (branchPress_.isValid()) {
            event->accept();
            return;
        }
    }
    if (_channelDelegate->setCategoryHover(row, event->pos()))
        viewport()->update();

    // Qt's default Manhattan-distance threshold is appropriate for channel
    // rows, but a category header also toggles on release. Suppress its
    // drag initiation until the pointer has deliberately moved vertically.
    if (!(event->buttons() & Qt::LeftButton)) {
        categoryPress = QModelIndex();
    } else if (categoryPress.isValid()) {
        if (categoryPress.data(ItemKindRole).toInt() == CategoryItemKind
            && qAbs(event->pos().y() - categoryPressY)
                >= qMax(12, 2 * QApplication::startDragDistance()))
            startDrag(Qt::MoveAction);
        event->accept();
        return;
    }

    SidebarTreeView::mouseMoveEvent(event);
}

void ChannelTree::mouseReleaseEvent(QMouseEvent* event)
{
    if (event && event->button() == Qt::RightButton) {
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        if (threadMode_ && branchPress_.isValid()) {
            const QModelIndex target = branchPress_;
            branchPress_ = QModelIndex();
            event->accept();
            if (threadBranchAt(event->pos()) == target)
                toggleThreadBranch(target.data(ItemAccountIdRole).toString(), target.data(ItemIdRole).toString());
            return;
        }
        const QModelIndex pressed = categoryPress;
        categoryPress = QModelIndex();
        if (sidebarDragActive) {
            finishInternalDrag(event->pos(), true);
            event->accept();
            return;
        }
        if (pressed.isValid()) {
            event->accept();
            QStyleOptionViewItem option;
            option.rect = visualRect(pressed);
            // Include the indentation gutter on styles with native branches.
            option.rect.setLeft(0);
            option.rect.setRight(viewport()->width() - 1);
            if (option.rect.contains(event->pos()))
                _channelDelegate->editorEvent(event, model(), option, pressed);
            return;
        }
    }
    SidebarTreeView::mouseReleaseEvent(event);
}

void ChannelTree::keyPressEvent(QKeyEvent* event)
{
    const auto header = highlightedIndex();
    const bool onHeader = SidebarItem::isCategory(header.data(ItemKindRole).toInt());
    const int key = event->key();
    auto* row = threadMode_ ? currentItem() : nullptr;
    if (!onHeader && row && row->data(ItemKindRole).toInt() == ChannelItemKind && row->childCount()
        && event->modifiers() == Qt::NoModifier && (key == Qt::Key_Left || key == Qt::Key_Right)) {
        const bool folded = row->childNode(0)->data(ItemKindRole).toInt() == SidebarItem::ThreadBranch;
        if (!event->isAutoRepeat() && folded == (key == Qt::Key_Right))
            toggleThreadBranch(row->data(ItemAccountIdRole).toString(), row->data(ItemIdRole).toString());
        event->accept();
        return;
    }
    if (onHeader && (key == Qt::Key_Return || key == Qt::Key_Enter)
        && (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::KeypadModifier)) {
        if (!event->isAutoRepeat()) toggleBranch(header);
        event->accept();
        return;
    }
    if (event->modifiers() == Qt::NoModifier && (key == Qt::Key_Up || key == Qt::Key_Down)) {
        const bool up = key == Qt::Key_Up;
        auto next = onHeader ? (up ? indexAbove(header) : indexBelow(header))
                             : SidebarTreeView::moveCursor(up ? MoveUp : MoveDown, Qt::NoModifier);
        while (SidebarItem::isCategory(next.data(ItemKindRole).toInt())) {
            if (highlightTarget(next)) {
                setHighlight(next);
                event->accept();
                return;
            }
            next = up ? indexAbove(next) : indexBelow(next);
        }
        if (onHeader) {
            if (next.isValid()) {
                clearHighlight();
                setCurrentIndex(next);
            }
            event->accept();
            return;
        }
    }
    if (onHeader) clearHighlight();
    SidebarTreeView::keyPressEvent(event);
}

QModelIndex ChannelTree::moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers)
{
    auto index = SidebarTreeView::moveCursor(action, modifiers);
    const bool backwards = action == MoveUp || action == MoveEnd
        || action == MovePageUp || action == MovePrevious;
    while (SidebarItem::isCategory(index.data(ItemKindRole).toInt())
           || (threadMode_ && index.data(ItemKindRole).toInt() == SidebarItem::ThreadBranch)) {
        if (action == MoveLeft || action == MoveRight)
            return currentIndex();
        index = backwards ? indexAbove(index) : indexBelow(index);
        if (!index.isValid()) return currentIndex();
    }
    return index;
}

void ChannelTree::leaveEvent(QEvent* event)
{
    if (threadMode_) viewport()->unsetCursor();
    if (_channelDelegate->setCategoryHover({}, {}))
        viewport()->update();
    SidebarTreeView::leaveEvent(event);
}

} // namespace Mattermost
