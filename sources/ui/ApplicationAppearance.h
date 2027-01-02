// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <functional>
#include "graphics/AppearancePalette.h"
class QWidget;
class QApplication;
class QString;
class QJsonArray;
namespace Mattermost {
inline constexpr char UnreadChannelProperty[] = "_matterleast_unreadChannel";

class ThreadAppearance final : public QObject {
    Q_OBJECT
public:
    static ThreadAppearance& instance();
    const AppearancePalette::ThreadColors& colors() const { return colors_; }
    void apply(const AppearancePalette::ThreadColors& colors);
signals:
    void changed();
private:
    AppearancePalette::ThreadColors colors_;
};

QString serverAppearanceMode(const QJsonArray& preferences);
void updateServerAppearance(const QJsonArray& preferences);
QObject* initializeApplicationAppearance(QApplication& app);
void followApplicationAppearance(QObject* context, std::function<void()> refresh);
void followMenuAppearance(QWidget* popup);
QString effectiveApplicationColorScheme();
QPalette::ColorRole documentHeaderRole();
QPalette documentHeaderPalette(const QPalette& source);
// Invalid means use the native Base brush.
QColor desktopChatBackground(const QString& scheme, const AppearancePalette& colors);
}
