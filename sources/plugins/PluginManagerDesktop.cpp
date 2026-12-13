// Desktop adapter extracted from PluginManager.cpp; licensing unchanged.
#include "PluginManagerDesktop.h"
#include "PluginManager.h"

#include <utility>
#include <QAction>
#include <QWidget>

#include "plugins/api/MainWindowOverlayInterface.h"
#include "plugins/api/WindowVisibilityAccessingHost.h"
#include "ui/WindowVisibilityMonitor.h"

namespace Mattermost::DesktopPlugins {
namespace {
const char PluginActionProperty[] = "matterleastPluginAction";
const char PluginIdProperty[] = "matterleastPluginId";

class WindowVisibilityHost final : public MatterLeast::PluginApi::WindowVisibilityAccessingHost
{
public:
    QMetaObject::Connection observeWindow(QWidget* window, QObject* context, Observer observer) override
    {
        if (!window || !context || !observer)
            return {};
        return WindowVisibilityMonitor::forWindow(*window).observe(context, std::move(observer));
    }

    QMetaObject::Connection observeFrames(QWidget* window, QObject* context, FrameObserver observer) override
    {
        if (!window || !context || !observer)
            return {};
        return WindowVisibilityMonitor::forWindow(*window).observeFrames(context, std::move(observer));
    }

    bool requestFrame(QWidget* window) override
    {
        return window && WindowVisibilityMonitor::forWindow(*window).requestFrame();
    }
};
} // namespace

void installWindowVisibilityHost(PluginManager& manager)
{
    manager.setWindowVisibilityHost(std::make_unique<WindowVisibilityHost>());
}

void attachMainWindow(PluginManager& manager, QWidget& window)
{
    const auto attachOverlay = [&window](QObject* object) {
        auto* overlay = object
            ? qobject_cast<MatterLeast::PluginApi::MainWindowOverlayInterface*>(object)
            : nullptr;
        if (overlay)
            overlay->attachToMainWindow(&window);
    };
    QObject::connect(&manager, &PluginManager::pluginActivated, &window, attachOverlay);
    for (auto* object : manager.enabledPluginObjects())
        attachOverlay(object);
}

QList<QAction*> createConversationMenuActions(
    PluginManager& pluginManager, QObject* parent,
    const QString& conversationId, const QString& threadRootId)
{
    QList<QAction*> result;
    for (const auto& entry : pluginManager.conversationMenuActions(conversationId, threadRootId)) {
        const auto& descriptor = entry.descriptor;
        if (descriptor.value(QStringLiteral("separatorBefore"), false).toBool()
            && !result.isEmpty() && !result.back()->isSeparator()) {
            auto* separator = new QAction(parent);
            separator->setSeparator(true);
            separator->setProperty(PluginActionProperty, true);
            separator->setProperty(PluginIdProperty, entry.pluginId);
            result.push_back(separator);
        }
        auto* action = new QAction(descriptor.value(QStringLiteral("text")).toString().trimmed(), parent);
        action->setProperty(PluginActionProperty, true);
        action->setProperty(PluginIdProperty, entry.pluginId);
        action->setEnabled(descriptor.value(QStringLiteral("enabled"), true).toBool());
        action->setCheckable(descriptor.value(QStringLiteral("checkable"), false).toBool());
        if (action->isCheckable())
            action->setChecked(descriptor.value(QStringLiteral("checked"), false).toBool());

        const QPointer<PluginManager> manager(&pluginManager);
        QObject::connect(action, &QAction::triggered, action,
                [manager, pluginId = entry.pluginId, actionId = entry.actionId,
                 conversationId, threadRootId](bool checked) {
            if (manager)
                manager->triggerConversationMenuAction(
                    pluginId, actionId, conversationId, threadRootId, checked);
        });
        result.push_back(action);
    }
    return result;
}

} // namespace Mattermost::DesktopPlugins
