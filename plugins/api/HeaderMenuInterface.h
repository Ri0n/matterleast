#pragma once

#include <QList>
#include <QString>
#include <QVariantHash>
#include <QtPlugin>

namespace MatterLeast::PluginApi {

/**
 * Contributes actions to application header menus. No QWidget or core object
 * crosses the ABI. The host queries descriptors immediately before showing
 * a menu and resolves the enabled plugin again before invoking an action.
 *
 * Context keys (QString):
 * - location: "sidebar", "chat" or "thread".
 * - accountId, conversationId, teamId, threadRootId: stable IDs for the
 *   owning conversation; absent or empty if not applicable. Sidebar is application-wide.
 *
 * Action descriptors use the same keys as ConversationMenuInterface:
 * id, text (required), enabled (default true), checkable, checked,
 * separatorBefore (default false). IDs must be unique within a menu.
 * Optional submenu (QVariantHash): id, text, exclusive (default false).
 * All children sharing a submenu ID for this plugin must use the same text
 * and exclusive flag. The host presents them under one submenu and, if
 * exclusive, puts its checkable actions into an exclusive action group.
 * The submenu is not itself an action and has no invocation ID.
 *
 * Use the provided accountId, not the currently selected account, for
 * conversation-scoped operations. Plugins must tolerate missing context
 * and return no actions when they do not support the requested menu.
 */
class HeaderMenuInterface
{
public:
    virtual ~HeaderMenuInterface() = default;

    virtual QList<QVariantHash> headerMenuActions(const QVariantHash& context) const = 0;
    virtual void headerMenuActionTriggered(const QString& actionId,
                                            const QVariantHash& context,
                                            bool checked) = 0;
};

} // namespace MatterLeast::PluginApi

#define MATTERLEAST_HEADER_MENU_IID "io.github.Ri0n.MatterLeast.HeaderMenu/1.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::HeaderMenuInterface, MATTERLEAST_HEADER_MENU_IID)
