/**
 * Copyright 2026 Sergei Ilinykh
 *
 * Adapted from AnyKeep's IconUtils by the same author.
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. If not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <cstdint>

#include <QString>

class QColor;
class QIcon;
class QPixmap;
class QSize;
class QAction;
class QMenu;
class QStyle;

namespace Mattermost {

/** Helpers for palette-aware symbolic and application icons. */
class IconUtils
{
public:
    static QIcon tintedIcon(const QIcon& icon, const QColor& color);
    static QIcon mutedIcon(const QStyle& style);
    // Fixed-size widgets can rasterize directly at the target screen resolution.
    static QPixmap tintedSymbolicPixmap(const QString& path, const QColor& color,
                                        const QSize& logicalSize, qreal devicePixelRatio);
    static QIcon tintedSymbolicIcon(const QString& path, const QColor& color);
    static QIcon symbolicIcon(const QString& path);
    static QIcon menuIcon(const QString& path);
    // Keep the menu resource path on persistent actions for palette changes.
    static void setMenuActionIcon(QAction& action, const QString& path);
    static void refreshMenuActionIcons(QMenu& menu);
    static QIcon applicationIcon(uint32_t notificationCount = 0,
                                 bool hasUnreadChannel = false);
};

} // namespace Mattermost
