/**
 * @file ServerDialogsMap.cpp
 * @brief Collection of dialogs, sent from the server
 * @author Lyubomir Filipov
 * @date Oct 17, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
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

#include "ServerDialogsMap.h"

#include <QTimer>

#include "Backend.h"

namespace Mattermost {

ServerDialogsMap::ServerDialogsMap(Backend& backend)
    : backend(backend)
{
}

ServerDialogsMap::~ServerDialogsMap() = default;

ServerDialogsMap::Pending& ServerDialogsMap::pending(const QString& triggerID)
{
    auto it = events.find(triggerID);
    if (it == events.end()) {
        it = events.insert(triggerID, Pending{});
        const auto generation = it->generation = ++nextGeneration;
        QTimer::singleShot(5000, this, [this, triggerID, generation] {
            const auto found = events.find(triggerID);
            if (found != events.end() && found->generation == generation)
                events.erase(found);
        });
    }
    return it.value();
}

void ServerDialogsMap::clear()
{
    events.clear();
}

void ServerDialogsMap::addEvent(const OpenDialogEvent& event)
{
    if (event.triggerID.isEmpty())
        return;
    auto& entry = pending(event.triggerID);
    if (entry.completed || entry.event)
        return;
    entry.event = event;
    complete(entry);
}

void ServerDialogsMap::addEvent(const QString& triggerID, const QString& channelId,
                                const QString& teamId, const QString& requestContext)
{
    if (triggerID.isEmpty() || channelId.isEmpty())
        return;
    auto& entry = pending(triggerID);
    if (entry.completed || !entry.channelId.isEmpty())
        return;
    entry.channelId = channelId;
    entry.teamId = teamId;
    entry.requestContext = requestContext;
    complete(entry);
}

void ServerDialogsMap::complete(Pending& entry)
{
    if (!entry.event || entry.channelId.isEmpty())
        return;

    // Mark consumed before calling the frontend, which may reenter the
    // backend or retire the session. Keep only a short-lived tombstone.
    const auto event = *entry.event;
    const auto channelId = entry.channelId;
    const auto teamId = entry.teamId;
    const auto requestContext = entry.requestContext;
    entry.completed = true;
    entry.event.reset();
    entry.channelId.clear();
    entry.teamId.clear();
    entry.requestContext.clear();
    if (requestContext.isEmpty())
        emit backend.serverInteractiveDialog(event.dialog, event.url, channelId, teamId);
    else
        emit backend.serverScopedInteractiveDialog(event.dialog, event.url, channelId, teamId, requestContext);
}

} /* namespace Mattermost */
