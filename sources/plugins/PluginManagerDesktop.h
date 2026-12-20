#pragma once

#include <QVariantHash>

class QAction;
class QMenu;
class QLayout;
class QWidget;

namespace Mattermost {
class PluginManager;

namespace DesktopPlugins {

// Called once by the desktop composition root for each newly created window.
// Window destruction disconnects the presentation from the runtime.
void attachMainWindow(PluginManager& manager, QWidget& window);
// Bind the stable own-profile avatar to enabled desktop decorations.
void attachProfileAvatar(QWidget& avatar, QLayout& profileTextLayout);
// Install desktop-only hosts before the runtime loads native plugins.
void installWindowVisibilityHost(PluginManager& manager);
// Rebuild just the plugin-owned actions before each popup. The menu owns all
// proxy actions; the context contains only stable IDs, not UI/core pointers.
void installHeaderMenu(QMenu& menu, const QVariantHash& context, QAction* before = nullptr);

} // namespace DesktopPlugins
} // namespace Mattermost
