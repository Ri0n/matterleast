// SPDX-License-Identifier: MIT
#pragma once
class QApplication;
class QString;
class QJsonArray;
namespace Mattermost {
QString serverAppearanceMode(const QJsonArray& preferences);
void updateServerAppearance(const QJsonArray& preferences);
void initializeApplicationAppearance(QApplication& app);
QString effectiveApplicationColorScheme();
}
