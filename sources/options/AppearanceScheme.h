// SPDX-License-Identifier: MIT
#pragma once

#include <QString>
#include "AppearanceCatalog.h"
#include "MLOptions.h"
#include "Settings.h"

namespace Mattermost::AppearanceScheme {

inline bool isNamedScheme(const QString& scheme)
{
    return scheme != QLatin1String("light") && scheme != QLatin1String("dark")
        && AppearanceCatalog::current().contains(scheme);
}

inline bool isManualScheme(const QString& scheme)
{
    return AppearanceCatalog::current().contains(scheme);
}

inline bool isDarkScheme(const QString& scheme)
{
    return AppearanceCatalog::current().dark(scheme);
}

// One-time desktop migration: the old global palette becomes the mapping
// for its own light/dark class, and the new mode preserves its forced use.
// Leave the legacy mobile option intact.
inline void migrateDesktopMode()
{
    auto* options = MLOptions::instance();
    if (!options->contains(APPEARANCE_DESKTOP_MODE)) {
        const auto previous = options->value<QString>(APPEARANCE_SCHEME, QStringLiteral("default"));
        QString mode = QStringLiteral("default");
        if (isManualScheme(previous)) {
            const bool dark = isDarkScheme(previous);
            options->setValue(dark ? APPEARANCE_SYSTEM_DARK_SCHEME : APPEARANCE_SYSTEM_LIGHT_SCHEME, previous);
            mode = dark ? QStringLiteral("dark") : QStringLiteral("light");
        }
        options->setValue(APPEARANCE_DESKTOP_MODE, mode);
    }
    // Normalize the historical Native sentinel to an empty override.
    for (const auto* key : {APPEARANCE_SYSTEM_LIGHT_SCHEME, APPEARANCE_SYSTEM_DARK_SCHEME}) {
        if (options->value<QString>(key) == QLatin1String("default"))
            options->setValue(key, QStringLiteral(""));
    }
}

inline bool desktopModeDark(const QString& mode, bool systemDark)
{
    if (mode == QLatin1String("dark"))
        return true;
    if (mode == QLatin1String("light"))
        return false;
    return systemDark;
}

inline QString desktopEffectiveScheme(const QString& mode, const QString& light,
                                      const QString& dark, bool systemDark)
{
    const bool darkMode = desktopModeDark(mode, systemDark);
    const auto& selected = darkMode ? dark : light;
    return isManualScheme(selected) && isDarkScheme(selected) == darkMode
        ? selected : QStringLiteral("default");
}

// The requested mode stays unchanged when the OS appearance changes.
// A missing/invalid mapping means the unmodified native system palette.
inline QString effectiveScheme(const QString& requested, const QString& light,
                               const QString& dark, bool systemDark)
{
    if (isManualScheme(requested))
        return requested;
    return desktopEffectiveScheme(QStringLiteral("default"), light, dark, systemDark);
}

} // namespace Mattermost::AppearanceScheme
