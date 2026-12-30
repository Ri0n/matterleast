// SPDX-License-Identifier: MIT
#pragma once

#include <QFontMetrics>

namespace Mattermost {
inline int navigationRowHeight(const QFont& font)
{
    // Allow two pixels above and below the 28px actions scaled by sizeInterfaceAction.
    return qMax(32, QFontMetrics(font).height() + 12);
}

inline int headerToolbarHeight(const QFont& font)
{
    return qMax(28, QFontMetrics(font).height() + 8) + 6;
}

inline int conversationHeaderHeight(const QFont& font)
{
    // Align the chat divider with the bottom edge of the sidebar filter row.
    return headerToolbarHeight(font) + qMax(26, QFontMetrics(font).height() + 12) + 1;
}
}
