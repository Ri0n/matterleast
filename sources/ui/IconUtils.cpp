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
#include <QApplication>
#include <QIconEngine>
#include <QStyleOption>
#include <QColor>
#include <QCommonStyle>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QMenu>
#include <QPalette>
#include <QPixmap>

namespace Mattermost {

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

namespace {

// A retained channel page owns many menu actions. Keep only the palette
// snapshot on each action and share the bounded SVG mask cache.
class SymbolicIconEngine final : public QIconEngine
{
public:
    SymbolicIconEngine(const QString& path, const QColor& normal, const QColor& highlight)
        : path_(path), normal_(normal), highlight_(highlight) {}

    QIconEngine* clone() const override
    {
        return new SymbolicIconEngine(path_, normal_, highlight_);
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        const int side = qMin(size.width(), size.height());
        return QSize(side, side);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        const bool highlighted = highlight_.isValid()
            && (mode == QIcon::Active || mode == QIcon::Selected);
        auto glyph = IconUtils::tintedSymbolicPixmap(path_, highlighted ? highlight_ : normal_,
                                                     actualSize(size, mode, state), 1.0);
        if (!highlighted && mode != QIcon::Normal && !glyph.isNull()) {
            QStyleOption option;
            option.palette = QGuiApplication::palette();
            return QApplication::style()->generatedIconPixmap(mode, glyph, &option);
        }
        return glyph;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        auto glyph = pixmap(size * scale, mode, state);
        glyph.setDevicePixelRatio(scale);
        return glyph;
    }
#endif

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
    {
        const auto pixels = rect.size() * painter->device()->devicePixelRatioF();
        painter->drawPixmap(rect, pixmap(pixels, mode, state));
    }

private:
    QString path_;
    QColor normal_;
    QColor highlight_;
};

QIcon makeSymbolicIcon(const QString& path, const QColor& normal, const QColor& highlight = {})
{
    // Validate through QtSvg so callers can still fall back for non-SVG paths.
    if (!normal.isValid() || SvgRasterCache::instance().raster(path, QSize(16, 16), 1.0).isNull())
        return {};
    return QIcon(new SymbolicIconEngine(path, normal, highlight));
}

} // namespace

QIcon IconUtils::tintedSymbolicIcon(const QString& path, const QColor& color)
{
    return makeSymbolicIcon(path, color);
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
    const auto icon = makeSymbolicIcon(path, palette.color(QPalette::WindowText),
                                       palette.color(QPalette::HighlightedText));
    return icon.isNull() ? QIcon(path) : icon;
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
