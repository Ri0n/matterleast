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

#include "IconUtils.h"
#include "SvgRasterCache.h"
#include "TrayBadgePainter.h"


#include <QAction>
#include <QColor>
#include <QCommonStyle>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QMenu>
#include <QPalette>
#include <QPixmap>

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QStyleHints>
#endif

namespace Mattermost {

bool IconUtils::isDarkColorScheme()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark) {
        return true;
    }
    if (scheme == Qt::ColorScheme::Light) {
        return false;
    }
#endif

    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

QIcon IconUtils::mutedIcon(const QStyle& style)
{
    const QIcon native = style.standardIcon(QStyle::SP_MediaVolumeMuted);
    if (!native.pixmap(20, 20).isNull()) {
        return native;
    }
    // Some native styles cannot provide the platform glyph without a native
    // window (e.g. offscreen). Use Qt's own standard icon, not a second asset.
    QCommonStyle fallback;
    return fallback.standardIcon(QStyle::SP_MediaVolumeMuted);
}

QIcon IconUtils::tintedIcon(const QIcon& source, const QColor& color)
{
    if (source.isNull() || !color.isValid()) {
        return {};
    }

    QIcon icon;
    for (int size : {16, 20, 22, 24, 32, 48, 64, 96}) {
        QPixmap pixmap = source.pixmap(size, size);
        if (pixmap.isNull()) {
            continue;
        }

        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), color);
        icon.addPixmap(pixmap);
    }
    return icon;
}

QPixmap IconUtils::tintedSymbolicPixmap(const QString& path, const QColor& color,
                                        const QSize& logicalSize, qreal devicePixelRatio)
{
    if (!color.isValid())
        return {};
    auto pixmap = SvgRasterCache::instance().raster(path, logicalSize, devicePixelRatio);
    if (!pixmap.isNull()) {
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), color);
    }
    return pixmap;
}

QIcon IconUtils::tintedSymbolicIcon(const QString& path, const QColor& color)
{
    if (path.isEmpty() || !color.isValid()) {
        return {};
    }

    // QIcon(":/icons/name") depends on the optional Qt SVG imageformat
    // plugin even when the SVG is embedded in qrc. Render through QtSvg
    // directly so icon-only controls never disappear on minimal systems.
    QIcon result;
    for (int size : {16, 20, 22, 24, 32, 48, 64, 96}) {
        const auto pixmap = tintedSymbolicPixmap(path, color, QSize(size, size), 1.0);
        if (!pixmap.isNull())
            result.addPixmap(pixmap);
    }
    return result;
}

QIcon IconUtils::symbolicIcon(const QString& path)
{
    const QColor color = QGuiApplication::palette().color(QPalette::WindowText);
    QIcon icon = tintedSymbolicIcon(path, color);
    return icon.isNull() ? QIcon(path) : icon;
}

QIcon IconUtils::menuIcon(const QString& path)
{
    const auto palette = QGuiApplication::palette();
    QIcon icon = symbolicIcon(path);
    // Desktop styles request Active or Selected for the highlighted action.
    for (const QSize& size : icon.availableSizes()) {
        const auto glyph = tintedSymbolicPixmap(path, palette.color(QPalette::HighlightedText), size, 1.0);
        icon.addPixmap(glyph, QIcon::Active);
        icon.addPixmap(glyph, QIcon::Selected);
    }
    return icon;
}

void IconUtils::setMenuActionIcon(QAction& action, const QString& path)
{
    action.setProperty("matterleastMenuIconPath", path);
    action.setIcon(menuIcon(path));
}

void IconUtils::refreshMenuActionIcons(QMenu& menu)
{
    for (QAction* action : menu.actions()) {
        const QString iconPath = action->property(
            "matterleastMenuIconPath").toString();
        if (!iconPath.isEmpty()) {
            action->setIcon(menuIcon(iconPath));
        }
        if (QMenu* submenu = action->menu()) {
            refreshMenuActionIcons(*submenu);
        }
    }
}

QIcon IconUtils::applicationIcon(uint32_t notificationCount,
                                 bool hasUnreadChannel)
{
    const QIcon source(QStringLiteral(":/icons/matterleast"));
    const TrayBadgeKind badge = trayBadgeKind(notificationCount, hasUnreadChannel);
    if (badge == TrayBadgeKind::None || source.isNull()) {
        return source;
    }

    QIcon icon;
    for (int size : {16, 20, 22, 24, 32, 48, 64, 128, 256}) {
        QPixmap pixmap = source.pixmap(size, size);
        if (pixmap.isNull()) {
            continue;
        }
        TrayBadgePainter::paint(pixmap, badge, notificationCount);
        icon.addPixmap(pixmap);
    }

    return icon.isNull() ? source : icon;
}

} // namespace Mattermost
