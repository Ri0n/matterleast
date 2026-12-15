// SPDX-License-Identifier: MIT
#pragma once
#include "SoundTheme.h"

namespace Mattermost {

// Preview is explicit user interaction, never an additional notification
// playback path. All preview callers share one optional audio player.
bool soundPreviewAvailable();
QString previewSound(const SoundChoice& choice);
void stopSoundPreview();
void blockSoundPreview(bool blocked);
SoundChoice persistedSound(SoundEvent event, bool allowed = true);

} // namespace Mattermost
