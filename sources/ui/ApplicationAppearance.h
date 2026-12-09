// SPDX-License-Identifier: MIT
#pragma once
class QApplication;
class QString;
namespace Mattermost {
void initializeApplicationAppearance(QApplication& app);
QString effectiveApplicationColorScheme();
}
