// SPDX-License-Identifier: MIT
#pragma once

class QWidget;
namespace SettingsForm { class Form; }

namespace Mattermost {
// Modal editor owns a private catalog until accepted.
void editColorSchemes(SettingsForm::Form& form, QWidget* parent);
}
