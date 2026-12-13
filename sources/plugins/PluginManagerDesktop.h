#pragma once

#include <QList>
#include <QString>

class QAction;
class QObject;
class QWidget;

namespace Mattermost {
class PluginManager;

namespace DesktopPlugins {

// Called once by the desktop composition root for each newly created window.
// Window destruction disconnects the presentation from the runtime.
void attachMainWindow(PluginManager& manager, QWidget& window);
// Install desktop-only hosts before the runtime loads native plugins.
void installWindowVisibilityHost(PluginManager& manager);
QList<QAction*> createConversationMenuActions(
    PluginManager& manager, QObject* parent,
    const QString& conversationId, const QString& threadRootId);

} // namespace DesktopPlugins
} // namespace Mattermost
