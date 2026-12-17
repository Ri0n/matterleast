#pragma once

#include <algorithm>

#include <QList>
#include <QRect>

namespace Mattermost {

// All widths use logical pixels. Content width includes the splitter handle;
// window width is the client width (the screen limit excludes native frames).
// Opening adds a second pane as wide as the current channel, subject to the
// screen limit. Closing keeps the width of the channel just before closing.
inline int threadWindowWidth(int windowWidth, int contentWidth, int channelWidth,
                             int handleWidth, int minimumThreadWidth, int maximumClientWidth, bool opening)
{
    const int chrome = std::max(0, windowWidth - contentWidth);
    const int desired = chrome + channelWidth
        + (opening ? std::max(channelWidth, minimumThreadWidth) + handleWidth : 0);
    if (opening)
        return std::max(windowWidth, std::min(desired, maximumClientWidth));
    return std::min(windowWidth, desired);
}

// Fixed-window policy: use the configured comfortable reading width.
inline QList<int> threadPaneSizes(int available, int comfortable)
{
    available = std::max(0, available);
    const int right = available / 2 < comfortable ? available - available / 2 : comfortable;
    return {available - right, right};
}

// Automatic resizing: prioritize keeping the channel at its previous width.
// If growth was limited, leave at least the dock minimum, subject to the
// available space. The splitter enforces any additional widget constraints.
inline QList<int> preservedChannelPaneSizes(int available, int channelWidth, int minimumThreadWidth)
{
    available = std::max(0, available);
    const int left = std::clamp(channelWidth, 0,
                                std::max(0, available - minimumThreadWidth));
    return {left, available - left};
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
