// SPDX-License-Identifier: MIT
#pragma once

namespace Mattermost {

// Shared two-step unread navigation policy. Geometry and authoritative read
// observations are provided by the respective viewport adapters.
class UnreadEdgeShortcut
{
public:
    void reset() { consumed_ = false; }

    void observeFirstUnread(bool lowerEdgeVisible, bool manualUnread)
    {
        if (lowerEdgeVisible && !manualUnread)
            consumed_ = true;
    }

    bool shouldJumpToEnd(bool manualUnread) const
    {
        return consumed_ && !manualUnread;
    }

private:
    bool consumed_ = false;
};

} // namespace Mattermost
