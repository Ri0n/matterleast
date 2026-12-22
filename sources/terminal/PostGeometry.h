// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>

namespace Mattermost {
struct PostGeometry {
    int authorX;
    int indent;
    int columns;
    int inlineStart;
    bool bubble;
    int left = 0;

    static PostGeometry measure(int width, bool framed, int timeCells, int authorCells, int singleLineCells)
    {
        const int author = framed ? 2 : std::min(10, timeCells) + 2;
        const int body = framed ? 2 : width >= 48 ? author : 0;
        // Leave a small gap on the opposite side even when the post wraps.
        const int gap = std::min(4, width / 16);
        const int available = framed ? std::min(96, width - body - 2 - gap) : width - body;
        const int start = author + authorCells + 2;
        const bool fits = !framed && singleLineCells > 0 && start + singleLineCells <= body + available;
        return {author, body, available, fits ? start : 0, framed};
    }

    int offset(bool headerLine) const { return headerLine && inlineStart ? inlineStart : indent; }
    void fitBubble(int paneWidth, bool outgoing, int timeCells, int authorCells, int contentCells)
    {
        if (!bubble) return;
        // The header needs seven cells beyond the author and time, four of
        // which are already included in the frame and its inner padding.
        const int header = std::min(10, timeCells) + authorCells + 3;
        columns = std::min(columns, std::max(header, contentCells));
        left = outgoing ? paneWidth - span() : 0;
    }

    int span() const { return indent + columns + (bubble ? 2 : 0); }
};
}
