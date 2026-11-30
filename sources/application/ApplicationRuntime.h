/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <QObject>

#include "application/ApplicationStartup.h"
#include "backend/AccountManager.h"
#include "backend/UserActivityMonitor.h"
#include "plugins/PluginManager.h"

namespace Mattermost {

// Application-scoped services. A frontend owns this runtime and releases
// its dependent presentations before destroying it.
class ApplicationRuntime final : public QObject
{
public:
    explicit ApplicationRuntime(AvatarValidator avatarValidator = {});

    // Initialize configuration and plugins before starting account restoration.
    void initialize();

    AccountManager& accounts() { return _accounts; }
    PluginManager& plugins() { return _plugins; }
    ApplicationStartup& startup() { return _startup; }
    UserActivityMonitor& activity() { return _activity; }

private:
    // C++ member lifetimes, not QObject parenting, own these services.
    // Startup and plugins must be destroyed before their account domain.
    AccountManager _accounts;
    PluginManager _plugins;
    ApplicationStartup _startup;
    UserActivityMonitor _activity;
};

} // namespace Mattermost
