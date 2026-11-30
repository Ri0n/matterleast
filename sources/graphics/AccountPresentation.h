/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <map>
#include <memory>

#include "graphics/AvatarService.h"

namespace Mattermost {

// One graphical presentation domain per live Backend, independent of View,
// selection, window and individual conversation widgets.
class AccountPresentation final
{
public:
    explicit AccountPresentation(Backend& backend) : _avatars(backend) {}
    AvatarService& avatars() { return _avatars; }

private:
    AvatarService _avatars;
};

// Owned by the graphical application, not by the network/account domain.
// Multi-account presenters receive this collection explicitly to select the
// presentation of a known session. It is not a general service registry.
class AccountPresentations final : public QObject
{
public:
    AccountPresentation& attach(Backend& backend);
    void detach(Backend& backend);
    AvatarService* avatarsFor(const Backend& backend) const;

private:
    std::map<const Backend*, std::unique_ptr<AccountPresentation>> _accounts;
};

} // namespace Mattermost
