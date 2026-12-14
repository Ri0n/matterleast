#pragma once

#include <algorithm>

#include <QList>
#include <QRect>

namespace Mattermost {

// All widths use logical pixels. Content width includes the splitter handle;
// window width is the client width (the screen limit excludes native frames).
// Preserve existing width on open if two comfortable panes already fit.
inline int threadWindowWidth(int windowWidth, int contentWidth, int comfortable,
                             int handleWidth, int maximumClientWidth, bool opening)
{
    const int chrome = std::max(0, windowWidth - contentWidth);
    const int desired = chrome + comfortable * (opening ? 2 : 1)
        + (opening ? handleWidth : 0);
    if (opening)
        return std::max(windowWidth, std::min(desired, maximumClientWidth));
    return std::min(windowWidth, desired);
}

// Compute from actual available pane space after the resize request. The
// window manager or widget minima may have prevented the requested growth.
inline QList<int> threadPaneSizes(int available, int comfortable)
{
    available = std::max(0, available);
    const int right = available / 2 < comfortable ? available - available / 2 : comfortable;
    return {available - right, right};
}

// Preserve the left edge whenever possible, shifting only to keep a growing
// normal window within its current screen's available horizontal geometry.
inline int fittedThreadFrameLeft(int left, int frameWidth, const QRect& available)
{
    if (!available.isValid() || frameWidth > available.width())
        return left;
    return std::clamp(left, available.left(), available.right() - frameWidth + 1);
}

} // namespace Mattermost
