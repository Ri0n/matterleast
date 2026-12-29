// Desktop adapter extracted from PluginManager.cpp; licensing unchanged.
#include "PluginManagerDesktop.h"
#include "PluginManager.h"

#include <utility>
#include <QAction>
#include <QActionGroup>
#include <QEvent>
#include <QLayout>
#include <QPointer>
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
// The host, not the decoration, reserves space beside the avatar. Keep
// normal header spacing when no plugin requests an overhang.
class ProfileAvatarSpacing final : public QObject
{
public:
    ProfileAvatarSpacing(QWidget& avatar, QLayout& layout)
        : QObject(&avatar), _layout(&layout), _defaultMargins(layout.contentsMargins())
    {
        avatar.installEventFilter(this);
        apply(avatar);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == parent() && event->type() == QEvent::DynamicPropertyChange
            && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName()
                == MatterLeast::PluginApi::ProfileAvatarRightOverhangProperty) {
            apply(*static_cast<QWidget*>(watched));
        }
        return false;
    }

private:
    void apply(const QWidget& avatar)
    {
        if (!_layout)
            return;
        const auto requests = avatar.property(
            MatterLeast::PluginApi::ProfileAvatarRightOverhangProperty).toMap();
        int overhang = 0;
        for (const auto& request : requests)
            overhang = qMax(overhang, qBound(0, request.toInt(), avatar.width()));
        auto margins = _defaultMargins;
        margins.setRight(margins.right() + overhang);
        if (_layout->contentsMargins() != margins)
            _layout->setContentsMargins(margins);
    }

    QPointer<QLayout> _layout;
    QMargins _defaultMargins;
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

void attachProfileAvatar(QWidget& avatar, QLayout& profileTextLayout)
{
    auto* manager = PluginManager::instance();
    if (!manager)
        return;
    new ProfileAvatarSpacing(avatar, profileTextLayout);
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
                if (auto* submenu = action->menu())
                    delete submenu;
                else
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

        struct Submenu {
            QMenu* menu = nullptr;
            QActionGroup* exclusive = nullptr;
        };
        QHash<QString, QHash<QString, Submenu>> submenus;
        bool first = true;
        for (const auto& entry : entries) {
            const auto& descriptor = entry.descriptor;
            const auto group = descriptor.value(QStringLiteral("submenu")).toHash();
            QMenu* target = &menu;
            QActionGroup* exclusive = nullptr;
            if (!group.isEmpty()) {
                auto& submenu = submenus[entry.pluginId][group.value(QStringLiteral("id")).toString()];
                if (!submenu.menu) {
                    if (!first && descriptor.value(QStringLiteral("separatorBefore"), false).toBool())
                        separator();
                    submenu.menu = new QMenu(group.value(QStringLiteral("text")).toString().trimmed(), &menu);
                    if (group.value(QStringLiteral("exclusive"), false).toBool()) {
                        submenu.exclusive = new QActionGroup(submenu.menu);
                        submenu.exclusive->setExclusive(true);
                    }
                    submenu.menu->menuAction()->setProperty(PluginIdProperty, entry.pluginId);
                    insert(submenu.menu->menuAction());
                    first = false;
                } else if (descriptor.value(QStringLiteral("separatorBefore"), false).toBool()) {
                    submenu.menu->addSeparator();
                }
                target = submenu.menu;
                exclusive = submenu.exclusive;
            } else if (!first && descriptor.value(QStringLiteral("separatorBefore"), false).toBool()) {
                separator();
            }
            first = false;
            auto* action = new QAction(
                descriptor.value(QStringLiteral("text")).toString().trimmed(), target);
            action->setProperty(PluginActionProperty, true);
            action->setProperty(PluginIdProperty, entry.pluginId);
            action->setEnabled(descriptor.value(QStringLiteral("enabled"), true).toBool());
            action->setCheckable(descriptor.value(QStringLiteral("checkable"), false).toBool());
            if (exclusive && action->isCheckable())
                exclusive->addAction(action);
            if (action->isCheckable())
                action->setChecked(descriptor.value(QStringLiteral("checked"), false).toBool());
            const QPointer<PluginManager> guard(manager);
            QObject::connect(action, &QAction::triggered, action,
                [guard, pluginId = entry.pluginId, actionId = entry.actionId, context](bool checked) {
                    if (guard)
                        guard->triggerHeaderMenuAction(pluginId, actionId, context, checked);
                });
            if (target == &menu)
                insert(action);
            else
                target->addAction(action);
        }
    });
}

} // namespace Mattermost::DesktopPlugins
