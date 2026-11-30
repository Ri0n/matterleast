/*
 * Copyright (c) 2026 Sergei Ilinykh
 * SPDX-License-Identifier: MIT
 */
#include "AccountPresentation.h"

#include "backend/Backend.h"

namespace Mattermost {

AccountPresentation& AccountPresentations::attach(Backend& backend)
{
    auto& presentation = _accounts[&backend];
    if (!presentation) {
        presentation = std::make_unique<AccountPresentation>(backend);
        connect(&backend, &QObject::destroyed, this, [this, key = &backend] {
            _accounts.erase(key);
        });
    }
    return *presentation;
}

void AccountPresentations::detach(Backend& backend)
{
    disconnect(&backend, nullptr, this, nullptr);
    _accounts.erase(&backend);
}

AvatarService* AccountPresentations::avatarsFor(const Backend& backend) const
{
    const auto it = _accounts.find(&backend);
    return it == _accounts.end() ? nullptr : &it->second->avatars();
}

} // namespace Mattermost
