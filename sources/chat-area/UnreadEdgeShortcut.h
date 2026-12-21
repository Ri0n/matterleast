// SPDX-License-Identifier: MIT
#pragma once

#include "AbstractPostSource.h"
#include "long-list/LongListCore.h"
#include <optional>

namespace Mattermost {

// One policy per viewport. The adapters supply concrete geometry and apply
// the requested scroll. A press never creates a read observation.
class UnreadEdgeShortcut
{
public:
    using Alignment = LongListCore::Alignment;
    struct Target {
        int index = -1;
        QString id;
    };
    struct Row {
        int measuredHeight = 0;
        bool bodyVisible = false;
    };

    void reset() { *this = {}; }

    // Called after the manual-unread gate has released, before advancing
    // the read cursor. A newer visible post alone cannot arm the shortcut.
    void observeFirstUnread(const AbstractPostSource& source, int first, int through, bool lowerEdgeVisible)
    {
        if (lowerEdgeVisible && first >= 0 && first <= through && source.isAuthoritativeRow(first)
            && source.isPostPositionAuthoritative(source.postIdAt(first)))
            consumed_ = true;
    }

    static Alignment alignment(int measuredHeight, int viewportHeight)
    {
        // Start an unknown or oversized row at its top to avoid consuming it.
        return measuredHeight > 0 && measuredHeight <= viewportHeight ? Alignment::Bottom : Alignment::Top;
    }

    // No row alignment means jump to the live end. Sparse targets may have
    // only a logical position until the first jump materializes the row.
    std::optional<Alignment> press(const AbstractPostSource& source, const Target& target,
                                   Row row, int viewportHeight, bool manualUnread)
    {
        const bool repeat = jump_.id.isEmpty() ? jump_.index == target.index : jump_.id == target.id;
        // The real measured body and semantic ID prove that the user
        // reached the target. Its absolute ordinal may still be provisional
        // in a sparse channel; jumping to the end is not a read observation.
        const bool sameTallPost = repeat && row.bodyVisible && row.measuredHeight > viewportHeight
            && !target.id.isEmpty() && source.isAuthoritativeRow(target.index);
        if (!manualUnread && (consumed_ || sameTallPost))
            return std::nullopt;
        jump_ = target;
        return alignment(row.measuredHeight, viewportHeight);
    }

    // Widgets may remap a deferred jump while waiting for measurement.
    void resolved(const Target& target) { jump_ = target; }

private:
    bool consumed_ = false;
    Target jump_;
};

} // namespace Mattermost
