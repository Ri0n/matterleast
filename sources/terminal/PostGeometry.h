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

    static PostGeometry measure(int width, bool framed, int timeCells, int authorCells, int singleLineCells)
    {
        const int author = framed ? 2 : std::min(10, timeCells) + 2;
        const int body = framed ? 2 : width >= 48 ? author : 0;
        const int available = framed ? std::min(96, width - body - 2) : width - body;
        const int start = author + authorCells + 2;
        const bool fits = !framed && singleLineCells > 0 && start + singleLineCells <= body + available;
        return {author, body, available, fits ? start : 0, framed};
    }

    int offset(bool headerLine) const { return headerLine && inlineStart ? inlineStart : indent; }
    int right() const { return indent + columns + (bubble ? 2 : 0); }
};
}
