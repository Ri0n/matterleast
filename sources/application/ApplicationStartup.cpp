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

#include "ApplicationStartup.h"

#include <QDebug>
#include <QPointer>

#include "application/ApplicationRuntime.h"
#include "backend/AccountManager.h"

namespace Mattermost {

ApplicationStartup::ApplicationStartup(ApplicationRuntime* runtime)
    : _runtime(runtime)
    , _migrations(runtime->accounts())
{
}

AccountManager& ApplicationStartup::accounts() const
{
    return _runtime->accounts();
}

void ApplicationStartup::start()
{
    if (_started)
        return;
    _started = true;

    qInfo("MatterLeast startup: loading saved account catalog and migration state");
    QString error;
    const bool valid = accounts().loadFromOptions(&error);
    if (!valid)
        qWarning() << "Cannot load saved account catalog:" << error;
    const QPointer<ApplicationStartup> guard(this);
    emit catalogLoaded(valid);
    if (!guard || !valid)
        return;

    _migrations.run([this, guard](MigrationManager::Result result) {
        if (!guard)
            return;
        qInfo() << "MatterLeast startup: migration callback result"
                << static_cast<int>(result)
                << "known-accounts" << accounts().allAccounts().size();
        if (result == MigrationManager::Result::UnsupportedVersion) {
            emit migrationFailed(MigrationError::UnsupportedVersion);
            return;
        }
        if (accounts().empty()) {
            if (result == MigrationManager::Result::Unavailable)
                emit migrationFailed(MigrationError::Unavailable);
            // No implicit login; an empty catalog is a usable application state.
            return;
        }
        // Restore all accounts in the active profile, not only the visible view.
        accounts().restoreActiveProfile();
        if (guard && accounts().activeBackend())
            emit activeBackendReady();
    });
}

void ApplicationStartup::cancelMigration()
{
    _migrations.cancel();
}

} // namespace Mattermost
