#include "ChannelTree.h"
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

    if (!renderingSidebar && event->button() == Qt::MiddleButton) {
        SidebarTreeNode* clickedItem = itemAt(eventPos);
        if (openItemInTab(clickedItem)) {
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
            categoryPressPosition = eventPos;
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
            && clickedItem->data(ItemKindRole).toInt() == ChannelItemKind) {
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

    const QModelIndex index = indexAt(event->pos());
    const bool hasAdd = index.isValid()
        && index.data(SidebarItem::CategoryActionRole).toBool();
    const bool hasMenu = index.isValid()
        && index.data(SidebarItem::CategoryMenuRole).toBool();
    const QRect rowRect = (hasAdd || hasMenu) ? visualRect(index) : QRect();
    const auto accessoryRect = [&rowRect](int slot) {
        return QRect(rowRect.right() - (slot + 1) * 30 + 1,
                     rowRect.top(), 30, rowRect.height());
    };
    const bool addHovered = hasAdd && accessoryRect(0).contains(event->pos());
    // The options icon is revealed on category-row hover, not only after
    // the pointer finds its otherwise invisible 30 px click target.
    const bool menuHovered = hasMenu && rowRect.contains(event->pos());

    if (_channelDelegate->setCategoryHover(index, addHovered, menuHovered))
        viewport()->update();

    // Qt's default Manhattan-distance threshold is appropriate for channel
    // rows, but a category header also toggles on release. Suppress its
    // drag initiation until the pointer has deliberately moved vertically.
    if (!(event->buttons() & Qt::LeftButton)) {
        categoryPress = QModelIndex();
    } else if (categoryPress.isValid()) {
        if (categoryPress.data(ItemKindRole).toInt() == CategoryItemKind
            && qAbs(event->pos().y() - categoryPressPosition.y())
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
            if (model()->hasChildren(next)) {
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
    while (SidebarItem::isCategory(index.data(ItemKindRole).toInt())) {
        if (action == MoveLeft || action == MoveRight)
            return currentIndex();
        index = backwards ? indexAbove(index) : indexBelow(index);
        if (!index.isValid()) return currentIndex();
    }
    return index;
}

void ChannelTree::leaveEvent(QEvent* event)
{
    if (_channelDelegate->setCategoryHover({}, false, false))
        viewport()->update();
    SidebarTreeView::leaveEvent(event);
}

} // namespace Mattermost
