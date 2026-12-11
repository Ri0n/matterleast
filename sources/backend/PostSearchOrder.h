// SPDX-License-Identifier: MIT
#pragma once

#include <QString>

namespace Mattermost::PostSearchOrder {

inline bool precedes(quint64 lhsTime, const QString& lhsId,
                     quint64 rhsTime, const QString& rhsId)
{
    return lhsTime != rhsTime ? lhsTime > rhsTime : lhsId < rhsId;
}

} // namespace Mattermost::PostSearchOrder
