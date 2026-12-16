#include "ChannelTree.h"
#include "ChannelItemDelegate.h"

#include <QApplication>
#include <QMouseEvent>
#include <QKeyEvent>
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
        auto* account = clickedItem
            ? accountForId(clickedItem->data(ItemAccountIdRole).toString()) : nullptr;
        if (account) {
            QString channelId;
            const int kind = clickedItem->data(ItemKindRole).toInt();
            if (kind == ChannelItemKind) {
                channelId = clickedItem->data(ItemIdRole).toString();
            } else if (kind == VirtualDestinationItemKind
                       && clickedItem->data(ItemDestinationRole).toInt()
                           == SidebarItem::PersonalDestination) {
                channelId = clickedItem->data(ItemChannelIdRole).toString();
                if (channelId.isEmpty() && account->storage()->loginUser) {
                    if (auto* personal = account->storage()->getDirectChannelByUserId(
                            account->storage()->loginUser->id))
                        channelId = personal->id;
                }
            }

            if (!channelId.isEmpty()) {
                account->navigation().openChannelInTab(channelId);
                event->accept();
                return;
            }
        }
    }

    if (event->button() == Qt::LeftButton) {
        unreadCategoryBranchPress = false;
        const auto pressedIndex = indexAt(eventPos);
        auto index = pressedIndex;
        // Some styles do not return a model index for the indentation gutter.
        if (!index.isValid())
            index = indexAt(QPoint(viewport()->width() / 2, eventPos.y()));
        auto* row = itemFromIndex(index);
        const QRect contents = visualRect(index);
        const int branchLeft = layoutDirection() == Qt::LeftToRight
            ? contents.left() - indentation() : contents.right() + 1;
        const QRect branch(branchLeft, contents.top(), indentation(), contents.height());
        if (!renderingSidebar && !sidebarDragActive && event->modifiers() == Qt::NoModifier
            && categoryShowsUnread(row) && model()->hasChildren(index)
            && contents.isValid() && branch.contains(eventPos)) {
            // QTreeView normally collapses the entire branch on this press.
            // Consume the native expander click and toggle only the unread gate.
            unreadCategoryBranchPress = true;
            categoryPress = false;
            toggleUnreadCategory(row);
            event->accept();
            return;
        }
        categoryPress = pressedIndex.isValid()
            && pressedIndex.data(ItemKindRole).toInt() == CategoryItemKind;
        categoryPressPosition = eventPos;
    }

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
    if (unreadCategoryBranchPress) {
        if (event->buttons() & Qt::LeftButton) {
            event->accept();
            return;
        }
        unreadCategoryBranchPress = false;
    }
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
    // Keep the normal press/release path so a jittery click still toggles.
    if (!(event->buttons() & Qt::LeftButton)) {
        categoryPress = false;
    } else if (categoryPress
               && qAbs(event->pos().y() - categoryPressPosition.y())
                    < qMax(12, 2 * QApplication::startDragDistance())) {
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
        categoryPress = false;
        if (unreadCategoryBranchPress) {
            unreadCategoryBranchPress = false;
            event->accept();
            return;
        }
    }
    if (sidebarDragActive && event->button() == Qt::LeftButton) {
        finishInternalDrag(event->pos(), true);
        event->accept();
        return;
    }
    SidebarTreeView::mouseReleaseEvent(event);
}

void ChannelTree::keyPressEvent(QKeyEvent* event)
{
    auto* row = currentItem();
    if (!renderingSidebar && !sidebarDragActive && categoryShowsUnread(row)
        && model()->hasChildren(currentIndex()) && event->modifiers() == Qt::NoModifier) {
        const int closeKey = layoutDirection() == Qt::LeftToRight ? Qt::Key_Left : Qt::Key_Right;
        const int openKey = layoutDirection() == Qt::LeftToRight ? Qt::Key_Right : Qt::Key_Left;
        const bool collapsed = categoryIsCollapsed(row);
        if (event->key() == closeKey || event->key() == Qt::Key_Minus) {
            if (!collapsed) {
                toggleUnreadCategory(row);
            } else if (event->key() == closeKey) {
                // The normal closed-branch Left action is to focus its parent.
                const QModelIndex parent = currentIndex().parent();
                if (parent.isValid() && parent != rootIndex())
                    setCurrentIndex(parent);
            }
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Plus || (event->key() == openKey && collapsed)) {
            if (collapsed)
                toggleUnreadCategory(row);
            event->accept();
            return;
        }
    }
    SidebarTreeView::keyPressEvent(event);
}

void ChannelTree::leaveEvent(QEvent* event)
{
    if (_channelDelegate->setCategoryHover({}, false, false))
        viewport()->update();
    SidebarTreeView::leaveEvent(event);
}

} // namespace Mattermost
