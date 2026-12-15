// SPDX-License-Identifier: MIT
#pragma once
#include "SoundTheme.h"

namespace Mattermost {

// Materialize a native-readable, volume-adjusted PCM WAV. The files are
// owned by a process-lifetime temporary directory; neither a notification
// server nor the local player needs to understand Qt resource URLs.
QString soundFileForChoice(const SoundChoice& choice);

} // namespace Mattermost
