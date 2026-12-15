// SPDX-License-Identifier: MIT
#pragma once

#include <QString>
#include "AppearanceCatalog.h"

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

// The requested mode stays unchanged when the OS appearance changes.
// A missing/invalid mapping means the unmodified native system palette.
inline QString effectiveScheme(const QString& requested, const QString& light,
                               const QString& dark, bool systemDark)
{
    if (isManualScheme(requested))
        return requested;
    const auto& selected = systemDark ? dark : light;
    if (isManualScheme(selected) && isDarkScheme(selected) == systemDark)
        return selected;
    return QStringLiteral("default");
}

} // namespace Mattermost::AppearanceScheme
