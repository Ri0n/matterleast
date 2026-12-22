#pragma once

#include <algorithm>

#include <QList>
#include <QRect>

namespace Mattermost {

// A wide channel retains its width, but the added thread does not need
// more than the configured reading width. The dock minimum always wins.
inline int preferredThreadPaneWidth(int channelWidth, int comfortable, int minimumThreadWidth)
{
    return std::max(minimumThreadWidth, std::min(channelWidth, comfortable));
}

// All widths use logical pixels. Content width includes the splitter handle;
// window width is the client width (the screen limit excludes native frames).
// Opening adds the preferred dock width, fitting the current screen even if
// the original window was already wider. Closing keeps the actual channel.
inline int threadWindowWidth(int windowWidth, int contentWidth, int channelWidth,
                             int handleWidth, int minimumThreadWidth, int comfortable,
                             int maximumClientWidth, bool opening, int restoredWidth = 0)
{
    const int chrome = std::max(0, windowWidth - contentWidth);
    const int dockWidth = restoredWidth > 0 ? std::max(minimumThreadWidth, restoredWidth)
        : preferredThreadPaneWidth(channelWidth, comfortable, minimumThreadWidth);
    const int desired = chrome + channelWidth + (opening ? dockWidth + handleWidth : 0);
    if (opening)
        return std::min(desired, maximumClientWidth);
    return std::min(windowWidth, desired);
}

// Fixed-window policy: use the configured comfortable reading width.
inline QList<int> threadPaneSizes(int available, int comfortable)
{
    available = std::max(0, available);
    const int right = available / 2 < comfortable ? available - available / 2 : comfortable;
    return {available - right, right};
}

// Automatic resizing: preserve the channel as closely as possible while
// respecting the dock minimum. Extra space goes to the channel, not the dock.
inline QList<int> preservedChannelPaneSizes(int available, int channelWidth,
                                          int minimumThreadWidth, int comfortable)
{
    available = std::max(0, available);
    const int preferred = preferredThreadPaneWidth(channelWidth, comfortable, minimumThreadWidth);
    const int right = std::clamp(available - channelWidth,
                                 std::min(minimumThreadWidth, available),
                                 std::min(preferred, available));
    return {available - right, right};
}

// Do not reposition the window. On platforms exposing a global frame
// position, only the space to the right of its current left edge is usable.
// Wayland does not expose that position, so the full available screen width
// is the best portable limit.
inline int availableThreadFrameWidth(int frameLeft, const QRect& available, bool positionKnown)
{
    if (!available.isValid())
        return 0;
    if (!positionKnown)
        return available.width();
    return std::clamp(available.right() - frameLeft + 1, 0, available.width());
}

} // namespace Mattermost
