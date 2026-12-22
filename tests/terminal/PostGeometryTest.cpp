// SPDX-License-Identifier: MIT
#include "terminal/PostGeometry.h"
#include <cstdio>

using Mattermost::PostGeometry;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Failed: %s at %d\n", #condition, __LINE__); return 1; } } while (0)

int main()
{
    for (int width = 36; width <= 320; ++width) {
        for (int author : {3, 20, 120}) {
            auto incoming = PostGeometry::measure(width, true, 5, author, 0);
            const int limit = incoming.columns;
            CHECK(limit > 0 && limit <= 96);
            for (int content : {0, 1, 28, limit, limit + 10}) {
                auto mine = incoming;
                auto theirs = incoming;
                mine.fitBubble(width, true, 5, author, content);
                theirs.fitBubble(width, false, 5, author, content);
                CHECK(mine.left > 0 && mine.left + mine.span() == width);
                CHECK(theirs.left == 0 && theirs.span() == mine.span());
                CHECK(mine.columns == std::min(limit, std::max(author + 8, content)));
                CHECK(mine.left + mine.offset(false) + mine.columns == width - 2);
            }
            auto compact = PostGeometry::measure(width, false, 5, author, 3);
            compact.fitBubble(width, true, 5, author, 3);
            CHECK(compact.left == 0 && compact.span() == width);
        }
    }
}
