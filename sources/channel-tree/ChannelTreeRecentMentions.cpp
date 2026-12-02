#include "ChannelTree.h"

#include <QVariant>

#include "RecentMentionsIcon.h"

namespace Mattermost {
SidebarTreeNode* ChannelTree::createRecentMentionsItem(
    SidebarTreeNode& teamItem, SidebarTreeNode& parentItem)
{
    auto* item = new SidebarTreeNode;
    parentItem.addChild(item);
    item->setData(ItemKindRole, VirtualDestinationItemKind);
    item->setData(ItemIdRole, QStringLiteral("virtual:recent-mentions"));
    item->setData(ItemTeamIdRole, teamItem.data(ItemTeamIdRole).toString());
    item->setData(ItemDestinationRole, SidebarItem::RecentMentionsDestination);
    item->setFlags(item->flags()
                   & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled
                       | Qt::ItemIsEditable));
    item->setText(tr("Recent Mentions"));
    item->setData(Qt::DecorationRole, recentMentionsIcon(palette()));
    return item;
}

} // namespace Mattermost
