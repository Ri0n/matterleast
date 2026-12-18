// SPDX-License-Identifier: MIT
#pragma once
#include "SoundTheme.h"

namespace Mattermost {

// Preview and themed notification sounds share one optional player.
// System sound themes use native notification delivery. An incoming ringtone takes precedence.
bool soundPreviewAvailable();
QString previewSound(const SoundChoice& choice);
void stopSoundPreview();
void blockSoundPreview(bool blocked);
void playLocalSound(SoundEvent event);
bool systemSoundInhibited();
SoundChoice persistedSound(SoundEvent event, bool allowed = true);

} // namespace Mattermost
