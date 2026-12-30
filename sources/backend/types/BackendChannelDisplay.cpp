/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "BackendChannel.h"

#include <algorithm>

#include "backend/Storage.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {

QString BackendChannel::localDisplayName(bool request) const
{
    if (type == directChannel) {
        if (const auto* peer = storage.getUserById(name)) {
            const auto local = storage.directoryName(peer->id, peer->username, request);
            if (!local.isEmpty()) return local;
        }
    } else if (type == groupChannel) {
        const auto title = groupTitle(true, request);
        if (!title.isEmpty()) return title;
    }
    return display_name;
}

QString BackendChannel::groupTitle(bool local, bool request) const
{
    if (type != groupChannel || members.isEmpty()) {
        return {};
    }

    bool localized = false;
    QStringList names;
    names.reserve(members.size());

    for (auto it = members.cbegin(); it != members.cend(); ++it) {
        const QString& userId = it.key();
        if (storage.loginUser && userId == storage.loginUser->id) {
            continue;
        }

        const BackendUser* user = storage.getUserById(userId);
        if (!user) {
            // Do not replace a complete server username list with a partial
            // display-name list. UserProfileService will call us again once all
            // channel member profiles are available.
            return {};
        }
        const auto label = local ? storage.directoryName(userId, user->username, request) : QString();
        if (!label.isEmpty()) localized = true;
        names.push_back(label.isEmpty() ? user->serverDisplayName() : label);
    }

    if (names.isEmpty() || (local && !localized)) {
        return {};
    }

    std::sort(names.begin(), names.end(), [](const QString& lhs, const QString& rhs) {
        return lhs.compare(rhs, Qt::CaseInsensitive) < 0;
    });

    return names.join(QStringLiteral(", "));
}

bool BackendChannel::refreshGroupDisplayName()
{
    const QString newDisplayName = groupTitle(false, false);
    if (newDisplayName.isEmpty()) return false;
    if (newDisplayName == display_name) {
        return false;
    }

    display_name = newDisplayName;
    emit onUpdated();
    return true;
}

} // namespace Mattermost
