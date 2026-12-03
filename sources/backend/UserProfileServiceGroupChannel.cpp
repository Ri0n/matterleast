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

#include "UserProfileService.h"

#include "backend/types/BackendChannel.h"
#include "backend/Backend.h"
#include "backend/Storage.h"

#include <QPointer>
#include <QTimer>
#include <utility>

namespace Mattermost {

namespace {

constexpr int GroupChannelMembersPageSize = 50;

} // namespace

void UserProfileService::ensureGroupChannelMembers(BackendChannel& channel,
                                                   std::function<void()> callback)
{
    // Group DMs are deliberately small, unlike normal channels. Keep their
    // eager member hydration for display-name reconstruction, but build it on
    // the same paged primitive used by the virtualized channel-member view.
    const QPointer<BackendChannel> guard(&channel);
    loadChannelMembersPage(
        channel, 0, GroupChannelMembersPageSize,
        [guard, callback = std::move(callback)](QStringList) mutable {
            if (guard)
                guard->refreshGroupDisplayName();
            if (callback) {
                callback();
            }
        });
}

void UserProfileService::ensureSidebarGroupDisplayName(BackendChannel& channel)
{
    if (channel.type != BackendChannel::groupChannel
        || backend.getStorage().getChannelById(channel.id) != &channel
        || sidebarGroupTitles.contains(&channel))
        return;
    sidebarGroupTitles.insert(&channel);
    const auto generation = _profileGeneration;
    const QPointer<BackendChannel> guard(&channel);
    connect(&channel, &QObject::destroyed, this, [this, key = &channel, generation] {
        if (_profileGeneration == generation)
            sidebarGroupTitles.remove(key);
    });

    // Source reconciliation may be inside begin/end model notifications.
    // Defer hydration until the projection has finished, never from paint().
    QTimer::singleShot(0, this, [this, guard, generation] {
        if (!guard || generation != _profileGeneration
            || backend.getStorage().getChannelById(guard->id) != guard.data())
            return;
        ensureGroupChannelMembers(*guard);
    });
}

} // namespace Mattermost
