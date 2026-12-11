/*
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#include "WebSocketEventHandler.h"

#include "Backend.h"
#include "UserPreferencesSync.h"

namespace Mattermost {

void WebSocketEventHandler::handlePreferences(const QVector<QJsonObject>& preferences,
                                              bool deleted)
{
    QJsonArray changes;
    for (const auto& preference : preferences)
        changes.append(preference);
    backend.preferences().receive(changes, deleted);
}

void WebSocketEventHandler::handleEvent(const PreferenceChangedEvent& event)
{
    handlePreferences(event.preferences, false);
}

void WebSocketEventHandler::handleEvent(const PreferencesChangedEvent& event)
{
    handlePreferences(event.preferences, false);
}

void WebSocketEventHandler::handleEvent(const PreferencesDeletedEvent& event)
{
    handlePreferences(event.preferences, true);
}

} // namespace Mattermost
