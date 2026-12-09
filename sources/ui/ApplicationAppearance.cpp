// SPDX-License-Identifier: MIT
#include "ApplicationAppearance.h"
#include "graphics/AppearancePalette.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include <QApplication>
#include <QStyleHints>

namespace Mattermost {
void initializeApplicationAppearance(QApplication& app)
{
    auto* option = MLOptions::instance()->optionObject<QString>(
        APPEARANCE_SCHEME, QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT));
    const auto apply = [](const QVariant& value) {
        const auto scheme = value.toString();
        const bool manual = scheme == QLatin1String("light") || scheme == QLatin1String("dark");
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(!manual ? Qt::ColorScheme::Unknown
            : scheme == QLatin1String("dark") ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#endif
        // An unresolved palette restores the platform/style roles. Explicit
        // palettes also work on Qt 5 and on platforms that ignore the hint.
        QApplication::setPalette(manual ? AppearancePalette::forScheme(scheme).widgetPalette()
                                         : QPalette());
    };
    QObject::connect(option, &MLOptionObject::changed, &app, apply);
    // Do not override an untouched platform palette at startup.
    if (option->value().toString() != QLatin1String(APPEARANCE_SCHEME_DEFAULT))
        apply(option->value());
}
}
