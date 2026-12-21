// SPDX-License-Identifier: MIT
#pragma once

#include <QLockFile>
#include <optional>

namespace Mattermost {

class ProfileLock final
{
public:
    enum class Result { Acquired, Busy, StorageError };

    // Call once after selecting the terminal profile and before creating runtime owners.
    [[nodiscard]] Result acquire();

private:
    std::optional<QLockFile> lock;
};

} // namespace Mattermost
