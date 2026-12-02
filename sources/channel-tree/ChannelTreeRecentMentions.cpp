#include "ChannelTree.h"

#include <QVariant>

#include "RecentMentionsIcon.h"

namespace Mattermost {
SidebarTreeRow* ChannelTree::createRecentMentionsItem(
    SidebarTreeRow& teamItem, SidebarTreeRow& parentItem)
{
    auto* item = new SidebarTreeRow;
    parentItem.addChild(item);
    item->setData(0, ItemKindRole, VirtualDestinationItemKind);
    item->setData(0, ItemIdRole, QStringLiteral("virtual:recent-mentions"));
    item->setData(0, ItemTeamIdRole, teamItem.data(0, ItemTeamIdRole).toString());
    item->setData(0, ItemDestinationRole, SidebarItem::RecentMentionsDestination);
    item->setFlags(item->flags()
                   & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled
                       | Qt::ItemIsEditable));
    item->setText(0, tr("Recent Mentions"));
    item->setIcon(0, recentMentionsIcon(palette()));
    return item;
}

} // namespace Mattermost
