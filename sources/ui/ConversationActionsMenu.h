#pragma once

#include <QString>
#include <QPoint>

class QMenu;
class QWidget;

namespace Mattermost {

class Account;

// One source of actions, labels, icons, permissions and handlers for the
// conversation header and the Channels/Unread/Attention context menus.
// QMenu remains owned by the caller: persistent in ChatArea, ephemeral for
// sidebar right-clicks. All actions resolve the channel by ID on activation.
class ConversationActionsMenu
{
public:
    static void addNotifications(QMenu& menu, Account& account, const QString& id,
                                 const QString& categoryTeam = {});
    static void exec(QWidget* parent, const QPoint& position, Account& account,
                     const QString& channelId, const QString& teamId, const QString& rootId = {});
    static void populate(QMenu& menu, Account& account,
                         const QString& channelId, const QString& teamId,
                         QWidget* dialogParent, const QString& rootId = {});
};

} // namespace Mattermost
