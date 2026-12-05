// SPDX-License-Identifier: MIT
#pragma once
#include "settings-form/SettingsForm.h"

namespace Mattermost {
// MatterLeast-specific adapter; the reusable form knows nothing about MLOptions.
SettingsForm::Form* createApplicationSettings(QObject* parent);
}
