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
#include "migrations/MigrationManager.h"

namespace Mattermost {

class AccountManager;
class ApplicationRuntime;

// Application-scoped startup sequencing. Presentation reacts synchronously to
// catalogLoaded before migration or session restoration can begin.
// ApplicationRuntime owns this object and its account domain.
class ApplicationStartup final : public QObject
{
    Q_OBJECT
public:
    enum class MigrationError { UnsupportedVersion, Unavailable };
    Q_ENUM(MigrationError)

    explicit ApplicationStartup(ApplicationRuntime* runtime);
    void start();
    void cancelMigration();

signals:
    void catalogLoaded(bool valid);
    void migrationFailed(MigrationError error);
    // Emitted once, only after migration has finished and no accounts exist.
    // Frontends decide how to present the credential form.
    void firstAccountRequired();
    void activeBackendReady();
    // Presentation only. Never implies an authenticated backend.
    void cachedSidebarReady();

private:
    AccountManager& accounts() const;
    ApplicationRuntime* const _runtime;
    MigrationManager _migrations;
    bool _started = false;
};

} // namespace Mattermost
