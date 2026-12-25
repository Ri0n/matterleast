// SPDX-License-Identifier: MIT
#pragma once

#include <QFontMetrics>

namespace Mattermost::ComposerMetrics {

inline constexpr int ActionSize = 30;
inline constexpr int DocumentMargin = 3;

inline int padding(const QFont& font)
{
    return qMax(2, QFontMetrics(font).lineSpacing() * 2 / 5);
}

// One empty line, independent of the user's minimum and the current draft.
inline int defaultHeight(const QFont& chat, const QFont& interfaceFont)
{
    const int action = ActionSize + qMax(0, QFontMetrics(interfaceFont).height() - 20);
    const int line = QFontMetrics(chat).lineSpacing() + 2 * DocumentMargin;
    return qMax(action, line) + 2 * padding(chat);
}

} // namespace Mattermost::ComposerMetrics
