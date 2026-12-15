// SPDX-License-Identifier: MIT
#pragma once
#include <functional>
#include <QtGlobal>

namespace Mattermost {

// One provider per desktop runtime; owns compositor / session-bus resources.
// Negative results mean unavailable, not active.
std::function<qint64()> makeWaylandIdleProvider();

} // namespace Mattermost
