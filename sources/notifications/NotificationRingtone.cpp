// SPDX-License-Identifier: MIT
#include "NotificationManager.h"
#include "DesktopSoundOutput.h"

namespace Mattermost {

void NotificationManager::setRinging(bool ringing)
{
    DesktopSoundOutput::instance().setRinging(ringing);
}

} // namespace Mattermost
