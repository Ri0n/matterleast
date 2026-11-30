/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#include "PluginManager.h"

#include <QAction>
#include <QWidget>

#include "plugins/api/MainWindowOverlayInterface.h"

namespace Mattermost {
namespace {
const char PluginActionProperty[] = "matterleastPluginAction";
const char PluginIdProperty[] = "matterleastPluginId";
} // namespace

void PluginManager::attachMainWindow(QWidget& window)
{
    if (_presentationOwner) {
        Q_ASSERT(_presentationOwner == &window);
        return;
    }
    _presentationOwner = &window;

    const auto attachOverlay = [&window](QObject* object) {
        auto* overlay = object
            ? qobject_cast<MatterLeast::PluginApi::MainWindowOverlayInterface*>(object)
            : nullptr;
        if (overlay)
            overlay->attachToMainWindow(&window);
    };
    connect(this, &PluginManager::pluginActivated, &window, attachOverlay);
    for (auto* object : enabledPluginObjects())
        attachOverlay(object);
}

QList<QAction*> PluginManager::createConversationMenuActions(
    QObject* parent, const QString& conversationId, const QString& threadRootId)
{
    QList<QAction*> result;
    for (const auto& entry : conversationMenuActions(conversationId, threadRootId)) {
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

        const QPointer<PluginManager> manager(this);
        connect(action, &QAction::triggered, action,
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

} // namespace Mattermost
