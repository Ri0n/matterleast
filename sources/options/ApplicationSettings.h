// SPDX-License-Identifier: MIT
#pragma once
#include "settings-form/SettingsForm.h"

namespace Mattermost {
class AppearanceCatalog;
QVariantMap applicationSchemeChoices(const AppearanceCatalog& catalog, bool desktop);
// MatterLeast-specific adapter; the reusable form knows nothing about MLOptions.
struct ApplicationSettingsFeatures {
    bool desktop = false;
    bool ai = false;
    QString updateChannelDefault;
    bool androidDownloads = false;
    bool messageNotificationSoundControl = false;
};
SettingsForm::Form* createApplicationSettings(QObject* parent,
    const ApplicationSettingsFeatures& features = {});
}
