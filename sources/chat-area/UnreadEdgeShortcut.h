// SPDX-License-Identifier: MIT
#pragma once

#include <QString>

namespace Mattermost {

// Shared two-step unread navigation policy. Geometry and authoritative read
// observations are provided by the respective viewport adapters.
class UnreadEdgeShortcut
{
public:
    void reset() { *this = {}; }

    // Remember an explicit arrow jump independently of read progress.
    // Sparse targets may have only a logical position until materialized.
    void jumpedTo(int index, const QString& postId)
    {
        jumpIndex_ = index;
        jumpId_ = postId;
    }

    void observeFirstUnread(bool lowerEdgeVisible, bool manualUnread)
    {
        if (lowerEdgeVisible && !manualUnread)
            consumed_ = true;
    }

    bool shouldJumpToEnd(bool manualUnread, int index, const QString& postId,
                         bool oversizedTargetVisible) const
    {
        if (manualUnread)
            return false;
        return consumed_ || (oversizedTargetVisible && !postId.isEmpty()
            && (jumpId_.isEmpty() ? jumpIndex_ == index : jumpId_ == postId));
    }

private:
    bool consumed_ = false;
    int jumpIndex_ = -1;
    QString jumpId_;
};

} // namespace Mattermost
