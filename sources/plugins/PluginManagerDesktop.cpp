// Desktop adapter extracted from PluginManager.cpp; licensing unchanged.
#include "PluginManagerDesktop.h"
#include "PluginManager.h"

#include <utility>
#include <QAction>
#include <QMenu>
#include <QWidget>

#include "plugins/api/MainWindowOverlayInterface.h"
#include "plugins/api/ProfileAvatarOverlayInterface.h"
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

void attachProfileAvatar(QWidget& avatar)
{
    auto* manager = PluginManager::instance();
    if (!manager)
        return;
    const auto attach = [&avatar](QObject* object) {
        auto* overlay = object
            ? qobject_cast<MatterLeast::PluginApi::ProfileAvatarOverlayInterface*>(object)
            : nullptr;
        if (overlay)
            overlay->attachToProfileAvatar(&avatar);
    };
    QObject::connect(manager, &PluginManager::pluginActivated, &avatar, attach);
    for (auto* object : manager->enabledPluginObjects())
        attach(object);
}

void installHeaderMenu(QMenu& menu, const QVariantHash& context, QAction* before)
{
    const QPointer<QAction> anchor(before);
    QObject::connect(&menu, &QMenu::aboutToShow, &menu, [&menu, context, anchor] {
        // Do not rebuild ordinary menu items or keep plugin-owned callbacks.
        for (auto* action : menu.actions()) {
            if (action->property(PluginActionProperty).toBool()) {
                menu.removeAction(action);
                delete action;
            }
        }
        auto* manager = PluginManager::instance();
        if (!manager)
            return;

        const auto entries = manager->headerMenuActions(context);
        if (entries.isEmpty())
            return;

        const auto insert = [&menu, &anchor](QAction* action) {
            action->setProperty(PluginActionProperty, true);
            menu.insertAction(anchor.data(), action);
        };
        const auto separator = [&menu, &insert] {
            auto* action = new QAction(&menu);
            action->setSeparator(true);
            insert(action);
        };
        const auto existing = menu.actions();
        const int position = anchor ? existing.indexOf(anchor.data()) : existing.size();
        if (position > 0 && !existing.at(position - 1)->isSeparator())
            separator();

        bool first = true;
        for (const auto& entry : entries) {
            const auto& descriptor = entry.descriptor;
            if (!first && descriptor.value(QStringLiteral("separatorBefore"), false).toBool())
                separator();
            first = false;

            auto* action = new QAction(
                descriptor.value(QStringLiteral("text")).toString().trimmed(), &menu);
            action->setProperty(PluginIdProperty, entry.pluginId);
            action->setEnabled(descriptor.value(QStringLiteral("enabled"), true).toBool());
            action->setCheckable(descriptor.value(QStringLiteral("checkable"), false).toBool());
            if (action->isCheckable())
                action->setChecked(descriptor.value(QStringLiteral("checked"), false).toBool());
            const QPointer<PluginManager> guard(manager);
            QObject::connect(action, &QAction::triggered, action,
                [guard, pluginId = entry.pluginId, actionId = entry.actionId, context](bool checked) {
                    if (guard)
                        guard->triggerHeaderMenuAction(pluginId, actionId, context, checked);
                });
            insert(action);
        }
    });
}

} // namespace Mattermost::DesktopPlugins
