#include "ui/FocusColor.h"
#include <QSet>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include "Settings.h"
#include "options/MLOptions.h"
#include <QtTest>

#include <QApplication>
#include <algorithm>
#include <cmath>
#include <QHBoxLayout>
#include <QIcon>
#include <QMenu>
#include <QStyleFactory>
#include <QStyleOptionMenuItem>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleOptionButton>
#include "ui/CompactPushButton.h"
#include <QWidget>

#include "channel-tree/ChannelIcons.h"
#include "ui/SvgRasterCache.h"
#include "ui/IconUtils.h"
#include "ui/TrayBadgePainter.h"
#include "ui/ButtonFeedback.h"
#include <QToolButton>
#include "ui/TrayBadgePolicy.h"
#include "ui/ThemeIconWidgets.h"
#include "graphics/AppearancePalette.h"
#include "graphics/SymbolicPixmap.h"
#include "options/AppearanceScheme.h"

using namespace Mattermost;

namespace {

// Reproduce the native macOS push-button layout margins even when CI runs
// with the offscreen platform and a different native style.
class NativeButtonMarginsStyle final : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;

    QRect subElementRect(SubElement element, const QStyleOption* option,
                         const QWidget* widget = nullptr) const override
    {
        if (element == SE_PushButtonLayoutItem) {
            if (const auto* button =
                    qstyleoption_cast<const QStyleOptionButton*>(option)) {
                if (!(button->features & QStyleOptionButton::Flat)) {
                    return option->rect.adjusted(0, 4, 0, -8);
                }
            }
        }
        return QProxyStyle::subElementRect(element, option, widget);
    }
};

QImage renderButton(QAbstractButton& button)
{
    QImage image(button.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    button.render(&painter);
    return image;
}

QPair<int, int> changedPixelLuma(const QImage& first, const QImage& second)
{
    qint64 firstSum = 0;
    qint64 secondSum = 0;
    int componentCount = 0;

    for (int y = 0; y < first.height(); ++y) {
        for (int x = 0; x < first.width(); ++x) {
            const QColor a = first.pixelColor(x, y);
            const QColor b = second.pixelColor(x, y);
            const int delta = qAbs(a.red() - b.red())
                + qAbs(a.green() - b.green())
                + qAbs(a.blue() - b.blue());
            if (delta < 30 || (a.alpha() < 32 && b.alpha() < 32)) {
                continue;
            }

            firstSum += a.red() + a.green() + a.blue();
            secondSum += b.red() + b.green() + b.blue();
            componentCount += 3;
        }
    }

    if (componentCount == 0) {
        return {-1, -1};
    }
    return {static_cast<int>(firstSum / componentCount),
            static_cast<int>(secondSum / componentCount)};
}

} // namespace

class ThemeIconWidgetsTest : public QObject
{
    Q_OBJECT
private slots:
    void symbolicIconsRenderOnDemand()
    {
        const auto path = QStringLiteral(":/icons/edit");
        const auto icon = IconUtils::tintedSymbolicIcon(path, Qt::red);
        QVERIFY(!icon.isNull());
        QVERIFY(icon.availableSizes().isEmpty());
        QVERIFY(IconUtils::menuIcon(path).availableSizes(QIcon::Selected).isEmpty());
        QCOMPARE(icon.actualSize(QSize(120, 113)), QSize(113, 113));

        QImage image(74, 74, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        icon.paint(&painter, QRect(0, 0, 37, 37));
        painter.end();
        QCOMPARE(image, IconUtils::tintedSymbolicPixmap(path, Qt::red, QSize(37, 37), 2.0).toImage());
        QVERIFY(IconUtils::tintedSymbolicIcon(QString(), Qt::red).isNull());
    }

    void mixedSidebarButtonContrast()
    {
        const auto colors = AppearancePalette::builtinForScheme(QStringLiteral("mattermostish"));
        const QScopedValueRollback<SelectionColors> restore(selectionColors(), colors.selection);
        QToolButton button;
        auto palette = colors.widgetPalette();
        button.setPalette(palette);
        setButtonZone(&button, ButtonZone::Chat);
        QCOMPARE(buttonInk(button, buttonColors(button), colors.text), colors.selection.messageText);
        setButtonZone(&button, ButtonZone::Sidebar);
        palette.setColor(QPalette::Window, colors.sidebarHeader);
        palette.setColor(QPalette::ButtonText, colors.sidebarHeaderText);
        button.setPalette(palette);
        QCOMPARE(buttonInk(button, buttonColors(button), colors.sidebarHeaderText), QColor(Qt::white));
        button.setAttribute(Qt::WA_UnderMouse);
        QCOMPARE(buttonInk(button, buttonColors(button), colors.sidebarHeaderText), QColor(Qt::white));
        button.setDown(true);
        QCOMPARE(buttonInk(button, buttonColors(button), colors.text), colors.selection.sidebarButtons.activeText);
        setButtonZone(&button, ButtonZone::Composer);
        QCOMPARE(buttonInk(button, buttonColors(button), colors.text), colors.selection.composerButtons.activeText);
        setButtonZone(&button, ButtonZone::Header);
        QCOMPARE(buttonColors(button).active, QColor("#335d89ea"));
        button.setProperty(MenuFeedbackProperty, true);
        QCOMPARE(buttonInk(button, buttonColors(button), colors.text), colors.selection.menuText);
    }

    void highlightedMenuIconsFollowPalette()
    {
        const auto saved = qApp->palette();
        QMenu menu;
        auto* action = menu.addMenu(QStringLiteral("Group A"))->addAction(QStringLiteral("Action A"));
        const auto path = QStringLiteral(":/icons/edit");
        IconUtils::setMenuActionIcon(*action, path);
        const auto retained = action->icon();
        for (const auto& id : {QStringLiteral("light"), QStringLiteral("dark")}) {
            auto palette = AppearancePalette::builtinForScheme(id).widgetPalette();
            palette.setColor(QPalette::HighlightedText, id == "light" ? Qt::red : Qt::green);
            qApp->setPalette(palette);
            for (auto mode : {QIcon::Normal, QIcon::Active, QIcon::Selected}) {
                const auto expected = palette.color(mode == QIcon::Normal
                    ? QPalette::WindowText : QPalette::HighlightedText);
                QCOMPARE(action->icon().pixmap(16, 16, mode).toImage(),
                         IconUtils::tintedSymbolicIcon(path, expected).pixmap(16, 16).toImage());
            }
            QVERIFY(!action->icon().pixmap(16, 16, QIcon::Disabled).isNull());

            {
                const QScopedValueRollback<SelectionColors> restoreSelection(selectionColors());
                const QColor customInk("#ece123");
                selectionColors().menuText = customInk;
                selectionColors().menuHoverText = QColor("#123456");
                QCOMPARE(action->icon().cacheKey(), retained.cacheKey());
                QCOMPARE(retained.pixmap(16, 16, QIcon::Active).toImage(),
                         IconUtils::tintedSymbolicIcon(path, QColor("#123456")).pixmap(16, 16).toImage());
                const auto expected = IconUtils::tintedSymbolicIcon(path, customInk).pixmap(16, 16).toImage();
                QCOMPARE(IconUtils::menuIcon(path).pixmap(16, 16, QIcon::Selected).toImage(), expected);
                QCOMPARE(action->icon().pixmap(16, 16, QIcon::Selected).toImage(), expected);
            }
            // Render an icon-only item so text cannot satisfy the color check.
            QScopedPointer<QStyle> style(QStyleFactory::create(QStringLiteral("Fusion")));
            if (style) {
                QStyleOptionMenuItem item;
                item.initFrom(&menu);
                item.rect = QRect(0, 0, 120, 32);
                item.state = QStyle::State_Enabled | QStyle::State_Selected;
                item.palette = palette;
                item.maxIconWidth = 20;
                item.icon = action->icon();
                QImage image(item.rect.size(), QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                style->drawControl(QStyle::CE_MenuItem, &item, &painter, &menu);
                painter.end();
                bool found = false;
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x)
                        found |= image.pixelColor(x, y) == palette.color(QPalette::HighlightedText);
                QVERIFY(found);
            }
        }
        qApp->setPalette(saved);
    }

    void manualSchemesHaveCoherentWidgetRoles()
    {
        const auto light = AppearancePalette::forScheme(QStringLiteral("light"));
        const auto dark = AppearancePalette::forScheme(QStringLiteral("dark"));
        QVERIFY(light.window.lightness() > 128);
        QVERIFY(dark.window.lightness() < 128);
        QVERIFY(light.text.lightness() < 128);
        QVERIFY(dark.text.lightness() > 128);
        for (const auto& scheme : {light, dark}) {
            const auto p = scheme.widgetPalette();
            QCOMPARE(p.color(QPalette::Window), scheme.window);
            QCOMPARE(p.color(QPalette::Text), scheme.text);
            QCOMPARE(p.color(QPalette::HighlightedText), scheme.accentText);
            QCOMPARE(p.color(QPalette::Disabled, QPalette::Text), scheme.muted);
            QVERIFY(scheme.chat.incoming != scheme.chat.outgoing);
        }
    }

    void threadModePreservesFixedColors()
    {
        auto scheme = AppearancePalette::builtinForScheme(QStringLiteral("light"));
        const auto fixed = QColor("#123456");
        scheme.threads.accents.fill(fixed);
        const auto entry = scheme.toEntry(QStringLiteral("Scheme A"), false);
        AppearanceCatalog catalog;
        QVERIFY(catalog.setEntry(QStringLiteral("custom-test"), entry));
        auto restored = AppearancePalette::fromEntry(catalog.entry(QStringLiteral("custom-test")));
        QVERIFY(restored.threads.randomHues);
        const auto id = QStringLiteral("starter-a");
        const auto palette = scheme.widgetPalette();
        QVERIFY(restored.threads.accentFor(id, palette) != fixed);
        restored.threads.randomHues = false;
        QCOMPARE(restored.threads.accentFor(id, palette), fixed);

        auto legacy = entry;
        auto chat = legacy.value("chat").toObject();
        chat.remove("randomThreadColors");
        legacy.insert("chat", chat);
        QVERIFY(!AppearancePalette::fromEntry(legacy).threads.randomHues);
    }

    void threadHuesDisperseSimilarIds()
    {
        AppearancePalette::ThreadColors colors;
        QPalette light, dark;
        light.setColor(QPalette::Base, Qt::white);
        dark.setColor(QPalette::Base, Qt::black);
        QSet<int> hues;
        int distinctNeighbors = 0;
        int previous = -1;
        for (int i = 0; i < 100; ++i) {
            const auto id = QStringLiteral("starter-%1").arg(i);
            const auto accent = colors.accentFor(id, light);
            const auto night = colors.accentFor(id, dark);
            QCOMPARE(accent, colors.accentFor(id, light));
            QCOMPARE(accent.hue(), night.hue());
            QVERIFY(accent.value() < night.value());
            QVERIFY(accent.saturation() > night.saturation());
            hues.insert(accent.hue());
            const int distance = qAbs(previous - accent.hue());
            if (i && qMin(distance, 360 - distance) >= 30) ++distinctNeighbors;
            previous = accent.hue();
        }
        QVERIFY(hues.size() > 70);
        QVERIFY(distinctNeighbors > 70);
    }

    void namedSchemesHaveReadableChatColors()
    {
        const auto luminance = [](const QColor& color) {
            const auto linear = [](qreal v) {
                return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
                + 0.0722 * linear(color.blueF());
        };
        const auto contrast = [&](const QColor& a, const QColor& b) {
            const auto x = luminance(a);
            const auto y = luminance(b);
            return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
        };
        for (const auto& name : {QStringLiteral("nordic"), QStringLiteral("forest"),
                 QStringLiteral("twilight"), QStringLiteral("lagoon"),
                 QStringLiteral("sandstone"), QStringLiteral("lavender")}) {
            QVERIFY(AppearanceScheme::isManualScheme(name));
            const auto p = AppearancePalette::forScheme(name);
            QCOMPARE(p.window, p.surface);
            QVERIFY(p.window != p.chat.background);
            for (const auto& bg : {p.window, p.chat.background, p.chat.incoming, p.chat.outgoing}) {
                QVERIFY2(contrast(p.text, bg) >= 4.5, qPrintable(name));
                QVERIFY2(contrast(p.link, bg) >= 4.5, qPrintable(name));
            }
            QVERIFY2(contrast(p.accentText, p.accent) >= 4.5, qPrintable(name));
            // Color scheme changes must not disable the Bubble wallpaper.
            QVERIFY2(p.chat.patternOpacity > 0 && p.chat.patternOpacity <= 1, qPrintable(name));
            if (name == QLatin1String("twilight")) {
                QVERIFY(p.chat.background.lightness() > 0);
                QVERIFY(p.chat.background.lightness() < p.window.lightness());
                QVERIFY(p.chat.background.lightness() < p.chat.incoming.lightness());
                QVERIFY(p.chat.incoming.lightness() < p.chat.outgoing.lightness());
                QVERIFY(p.chat.outgoing.lightness() < 128);
                for (const auto& bg : {p.window, p.header, p.chat.background, p.chat.incoming, p.chat.outgoing}) {
                    QVERIFY(bg.blue() > bg.red());
                }
                for (const auto& bg : {p.window, p.header, p.chat.background, p.chat.incoming, p.chat.outgoing}) {
                    QVERIFY(contrast(p.text, bg) >= 4.5);
                    QVERIFY(contrast(p.link, bg) >= 4.5);
                    QVERIFY(contrast(p.muted, bg) >= 4.5);
                    QVERIFY(contrast(p.placeholder, bg) >= 4.5);
                }
            }
        }
    }

    void trayBadgePriorityAndChannelEligibility()
    {
        QVERIFY(trayBadgeKind(0, false) == TrayBadgeKind::None);
        QVERIFY(trayBadgeKind(0, true) == TrayBadgeKind::ChannelUnread);
        QVERIFY(trayBadgeKind(1, false) == TrayBadgeKind::Attention);
        QVERIFY(trayBadgeKind(12, true) == TrayBadgeKind::Attention);

        QVERIFY(isTrayUnreadChannel(true, true, false, true));
        QVERIFY(!isTrayUnreadChannel(false, true, false, true)); // DM/GM
        QVERIFY(!isTrayUnreadChannel(true, false, false, true)); // untracked
        QVERIFY(!isTrayUnreadChannel(true, true, true, true));  // muted
        QVERIFY(!isTrayUnreadChannel(true, true, false, false)); // read
    }

    void trayBadgesCutAnActualTransparentHalo()
    {
        // A fully opaque synthetic source proves that the ring removes icon
        // pixels instead of painting an arbitrary light/dark outline.
        for (int size : {16, 32, 64, 128}) {
            for (TrayBadgeKind kind :
                 {TrayBadgeKind::Attention, TrayBadgeKind::ChannelUnread}) {
                QPixmap pixmap(size, size);
                const QColor background(50, 75, 90);
                pixmap.fill(background);
                TrayBadgePainter::paint(pixmap, kind, 18);
                const QImage result = pixmap.toImage();

                QCOMPARE(result.pixelColor(0, 0), background);
                int clearCount = 0;
                int redCount = 0;
                int blueCount = 0;
                // The halo extends to the image edge at tiny 16px sizes.
                // Scan the whole originally-opaque image; antialiasing can
                // produce a partially cleared rim rather than a zero-alpha
                // center pixel at the smallest resolution.
                for (int y = 0; y < size; ++y) {
                    for (int x = 0; x < size; ++x) {
                        const QColor color = result.pixelColor(x, y);
                        if (color.alpha() < 128) {
                            ++clearCount;
                        }
                        if (color.alpha() > 200 && color.red() > 170
                            && color.red() > color.blue() + 60) {
                            ++redCount;
                        }
                        if (color.alpha() > 200 && color.blue() > 170
                            && color.blue() > color.red() + 60) {
                            ++blueCount;
                        }
                    }
                }

                QVERIFY2(clearCount > 0, qPrintable(
                    QStringLiteral("No alpha-cutout ring at %1px (kind=%2)")
                        .arg(size).arg(static_cast<int>(kind))));
                if (kind == TrayBadgeKind::Attention) {
                    QVERIFY(redCount > 0);
                    QCOMPARE(blueCount, 0);
                } else {
                    QVERIFY(blueCount > 0);
                    QCOMPARE(redCount, 0);
                }
            }
        }
    }

    void trayBadgePainterKeepsLogicalGeometryAtHighDpi()
    {
        QPixmap pixmap(128, 128);
        pixmap.setDevicePixelRatio(2.0);
        const QColor background(50, 75, 90);
        pixmap.fill(background);
        TrayBadgePainter::paint(pixmap, TrayBadgeKind::ChannelUnread);
        const QImage result = pixmap.toImage();

        QCOMPARE(result.pixelColor(0, 0), background);
        int cutoutPixels = 0;
        for (int y = 64; y < result.height(); ++y) {
            for (int x = 64; x < result.width(); ++x) {
                if (result.pixelColor(x, y).alpha() == 0) {
                    ++cutoutPixels;
                }
            }
        }
        QVERIFY(cutoutPixels > 0);
    }

    void applicationTrayIconUsesOnlyOneBadge()
    {
        const QIcon normal = IconUtils::applicationIcon();
        const QIcon blue = IconUtils::applicationIcon(0, true);
        const QIcon red = IconUtils::applicationIcon(4, true);
        const QIcon redOnly = IconUtils::applicationIcon(4, false);
        QVERIFY(!normal.isNull());
        QVERIFY(!blue.isNull());
        QVERIFY(!red.isNull());
        QVERIFY(!redOnly.isNull());

        const QImage normalImage = normal.pixmap(64, 64).toImage();
        const QImage blueImage = blue.pixmap(64, 64).toImage();
        const QImage redImage = red.pixmap(64, 64).toImage();
        const QImage redOnlyImage = redOnly.pixmap(64, 64).toImage();
        QVERIFY(normalImage != blueImage);
        QVERIFY(blueImage != redImage);
        // A pending unread channel must never leak a second dot when
        // personal attention is also present.
        QCOMPARE(redImage, redOnlyImage);
    }

    void iconsRenderWithoutAnyImageformatPlugins()
    {
        // Reproduce a minimal Debian/Qt installation with no qsvg plugin.
        // The QPA plugin is already loaded by QApplication at this point.
        const QStringList originalPaths = QCoreApplication::libraryPaths();
        QCoreApplication::setLibraryPaths({});
        const QStringList resources {
            QStringLiteral("emoji"), QStringLiteral("message-balloon"),
            QStringLiteral("bookmark"), QStringLiteral("bookmark-filled"),
            QStringLiteral("more-horizontal"),
            QStringLiteral("link"),
            QStringLiteral("image"), QStringLiteral("format-bullet-list"),
            QStringLiteral("format-numbered-list"),
            QStringLiteral("message-priority"), QStringLiteral("add"),
            QStringLiteral("search"), QStringLiteral("members"),
            QStringLiteral("burger"), QStringLiteral("filter-variant"),
            QStringLiteral("pin"), QStringLiteral("mark-all-read")
        };
        for (const QString& name : resources) {
            const QString path = QStringLiteral(":/icons/") + name;
            const QIcon icon = IconUtils::tintedSymbolicIcon(path, Qt::black);
            QVERIFY2(!icon.isNull(), qPrintable(path));
            const QImage rendered = icon.pixmap(24, 24).toImage();
            QVERIFY2(!rendered.isNull(), qPrintable(path));
            bool hasVisiblePixel = false;
            for (int y = 0; y < rendered.height() && !hasVisiblePixel; ++y) {
                for (int x = 0; x < rendered.width(); ++x) {
                    if (rendered.pixelColor(x, y).alpha() > 100) {
                        hasVisiblePixel = true;
                        break;
                    }
                }
            }
            QVERIFY2(hasVisiblePixel, qPrintable(path));
        }
        const QPixmap svg = SvgRasterCache::instance().raster(
            QStringLiteral(":/icons/link"), QSize(20, 20), 1.5);
        QVERIFY(!svg.isNull());
        QCoreApplication::setLibraryPaths(originalPaths);
    }

    void unreadFilterUsesCompassSvgInsteadOfSystemFonts()
    {
        const QString path = QStringLiteral(":/icons/filter-variant");
        const QIcon original(path);
        QVERIFY2(!original.isNull(), "Compass filter-variant missing from resource.qrc");

        const QImage shape = original.pixmap(24, 24).toImage();
        QVERIFY(!shape.isNull());
        // Exact Mattermost Compass F0236 geometry: horizontal bars of
        // decreasing widths (18, 12 and 4 units), not an envelope/info icon.
        QVERIFY(shape.pixelColor(4, 7).alpha() > 200);
        QVERIFY(shape.pixelColor(7, 12).alpha() > 200);
        QVERIFY(shape.pixelColor(11, 17).alpha() > 200);
        QVERIFY(shape.pixelColor(6, 17).alpha() < 10);
        QVERIFY(shape.pixelColor(20, 12).alpha() < 10);

        const QColor inactive(32, 72, 104);
        const QColor active(215, 101, 30);
        const QIcon normal = IconUtils::tintedSymbolicIcon(path, inactive);
        const QIcon highlighted = IconUtils::tintedSymbolicIcon(path, active);
        QVERIFY(!normal.isNull());
        QVERIFY(!highlighted.isNull());
        QCOMPARE(normal.pixmap(24, 24).toImage().pixelColor(11, 7), inactive);
        QCOMPARE(highlighted.pixmap(24, 24).toImage().pixelColor(11, 7), active);
    }

    void sidebarToolbarIconsUseSharedPaletteTinting()
    {
        // The team actions and unread filter use the same IconUtils paths as
        // other controls. Include the painted '#' icon in the tint check.
        const QList<QPair<QIcon, QIcon>> icons {
            {IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/add"), Qt::white),
             IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/add"), Qt::black)},
            {IconUtils::tintedIcon(ChannelIcons::channel(), Qt::white),
             IconUtils::tintedIcon(ChannelIcons::channel(), Qt::black)},
            {IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/filter-variant"), Qt::white),
             IconUtils::tintedSymbolicIcon(QStringLiteral(":/icons/filter-variant"), Qt::black)}
        };
        for (const auto& pair : icons) {
            QVERIFY(!pair.first.isNull());
            QVERIFY(!pair.second.isNull());
            const auto luma = changedPixelLuma(
                pair.first.pixmap(24, 24).toImage(),
                pair.second.pixmap(24, 24).toImage());
            QVERIFY2(luma.first >= luma.second + 100,
                     "Sidebar toolbar icon must be tinted from the current palette");
        }

        // A palette preview may request a different ink from the live toolbar.
        // Both must preserve the original coverage at fractional screen scales.
        QPixmap mask(33, 33);
        mask.fill(QColor(0, 0, 255, 128));
        const QIcon supplied(mask);
        const auto original = supplied.pixmap(33, 33).toImage();
        const auto preview = IconUtils::tintedIcon(supplied, Qt::red);
        QVERIFY(preview.availableSizes().isEmpty());
        const auto toolbar = tintedIconPixmap(supplied, Qt::green, QSize(22, 22), 1.5);
        QCOMPARE(toolbar.devicePixelRatioF(), 1.5);
        QCOMPARE(toolbar.size(), mask.size());
        QCOMPARE(toolbar.toImage().pixelColor(32, 32), QColor(0, 255, 0, 128));
        QCOMPARE(preview.pixmap(33, 33).toImage().pixelColor(16, 16), QColor(255, 0, 0, 128));
        QCOMPARE(supplied.pixmap(33, 33).toImage(), original);
    }

    void compactButtonCorners()
    {
        QWidget toolbar;
        ThemeToolButton filter(&toolbar);
        filter.setCheckable(true);
        filter.setAutoRaise(true);
        filter.setProperty(ThemeIconToolbarProperty, true);
        ThemeIconButton action(&toolbar);
        for (const QSize size : { QSize(17, 26), QSize(28, 28), QSize(60, 32) }) {
            filter.setFixedSize(size);
            action.setFixedSize(size);
            for (const qreal scale : { 1.0, 1.5 }) {
                QPalette palette = toolbar.palette();
                palette.setColor(QPalette::Window, scale == 1 ? Qt::white : Qt::black);
                palette.setColor(QPalette::Highlight, scale == 1 ? Qt::red : Qt::blue);
                toolbar.setPalette(palette);
                const auto render = [scale, size](QAbstractButton& button) {
                    QImage image(size * scale, QImage::Format_ARGB32_Premultiplied);
                    image.setDevicePixelRatio(scale);
                    image.fill(Qt::transparent);
                    button.render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
                    return image;
                };
                filter.setChecked(false);
                filter.setAttribute(Qt::WA_UnderMouse);
                action.setAttribute(Qt::WA_UnderMouse);
                QCOMPARE(render(filter), render(action));
                filter.setDown(true);
                action.setDown(true);
                QCOMPARE(render(filter), render(action));
                filter.setDown(false);
                action.setDown(false);
                filter.setAttribute(Qt::WA_UnderMouse, false);
                filter.setChecked(true);
                const auto solid = render(filter);
                QCOMPARE(solid.pixelColor(solid.width() / 2, solid.height() / 2),
                         palette.color(QPalette::Highlight));
                QCOMPARE(solid.pixelColor(qRound(scale), qRound(scale)).alpha(), 0);
                QVERIFY(solid.pixelColor(qRound(4 * scale), qRound(2 * scale)).alpha() > 200);
                filter.setProperty(ThemeIconToolbarProperty, false);
                const auto outlined = render(filter);
                for (int x = 0; x < outlined.width(); ++x)
                    QCOMPARE(outlined.pixelColor(x, 0).alpha(), 0);
                filter.setProperty(ThemeIconToolbarProperty, true);
            }
        }
    }

    void symbolicIconTracksApplicationPalette()
    {
        const QPalette original = qApp->palette();
        ThemeIconButton button;
        button.setFixedSize(32, 32);
        button.setIconSize(QSize(24, 24));
        button.setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/bell"));
        button.show();

        QPalette dark = original;
        dark.setColor(QPalette::ButtonText, Qt::white);
        qApp->setPalette(dark);
        QCoreApplication::processEvents();
        const QImage darkImage = renderButton(button);

        QPalette light = original;
        light.setColor(QPalette::ButtonText, Qt::black);
        qApp->setPalette(light);
        QCoreApplication::processEvents();
        const QImage lightImage = renderButton(button);

        qApp->setPalette(original);

        // Native Qt styles may paint a platform-specific button/window
        // background even though ThemeIconButton itself only paints the
        // symbolic glyph. Compare only pixels that actually changed between
        // the two palette renders, which isolates the palette-sensitive icon
        // from that invariant style chrome on both Qt 5 and Qt 6.
        const auto luma = changedPixelLuma(darkImage, lightImage);
        QVERIFY(luma.first >= 0);
        QVERIFY(luma.second >= 0);
        QVERIFY(luma.first > luma.second + 100);
    }

    void markAllReadGlyphIsCompactAndHasDistinctEnabledState()
    {
        const auto path = QStringLiteral(":/icons/mark-all-read");
        for (const qreal dpr : {1.0, 1.5, 2.0}) {
            const auto pixmap = SvgRasterCache::instance().raster(path, QSize(20, 20), dpr);
            QVERIFY(!pixmap.isNull());
            const auto image = pixmap.toImage();
            QRect ink;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    if (image.pixelColor(x, y).alpha() >= 128)
                        ink |= QRect(x, y, 1, 1);
                }
            }
            QVERIFY(ink.width() >= 14 * dpr);
            QVERIFY(ink.height() <= 11 * dpr);
            QVERIFY(ink.width() > ink.height() * 1.5);
            QVERIFY(qAbs(ink.center().y() - image.rect().center().y()) <= 2 * dpr);
        }

        ThemeIconButton button;
        button.setFixedSize(28, 28);
        button.setIconSize(QSize(20, 20));
        button.setProperty(ThemeIconResourceProperty, path);
        button.setProperty(ThemeIconToolbarProperty, true);
        for (const bool dark : {true, false}) {
            const QColor fg = dark ? Qt::white : Qt::black;
            const QColor bg = dark ? Qt::black : Qt::white;
            QPalette p = button.palette();
            p.setColor(QPalette::Window, bg);
            p.setColor(QPalette::Button, bg);
            p.setColor(QPalette::ButtonText, fg);
            button.setPalette(p);
            button.setEnabled(true);
            const auto active = renderButton(button);
            button.setEnabled(false);
            const auto inactive = renderButton(button);
            const auto luma = changedPixelLuma(active, inactive);
            QVERIFY(luma.first >= 0 && luma.second >= 0);
            QVERIFY(dark ? luma.first > luma.second + 60
                         : luma.second > luma.first + 60);
        }
    }

    void activityFilterIconsTrackCheckedStateAndPalette_data()
    {
        QTest::addColumn<QIcon>("icon");
        QTest::addColumn<QString>("resource");
        QTest::newRow("following") << QIcon() << QStringLiteral(":/icons/message-balloon");
        QTest::newRow("direct") << ChannelIcons::member() << QString();
        QTest::newRow("channels") << ChannelIcons::conversation(BackendChannel::publicChannel) << QString();
        QTest::newRow("muted") << IconUtils::mutedIcon(*qApp->style()) << QString();
    }

    void activityFilterIconsTrackCheckedStateAndPalette()
    {
        QFETCH(QIcon, icon);
        QFETCH(QString, resource);
        QVERIFY(!resource.isEmpty() || !icon.pixmap(20, 20).isNull());

        ThemeIconButton button;
        button.setProperty(ThemeIconResourceProperty, resource);
        button.setFixedSize(28, 28);
        button.setIconSize(QSize(20, 20));
        button.setIcon(icon);
        button.setProperty(ThemeIconToolbarProperty, true);
        button.setCheckable(true);
        for (const bool dark : {true, false}) {
            const QColor fg = dark ? Qt::white : Qt::black;
            const QColor bg = dark ? Qt::black : Qt::white;
            const QColor accent(255, 0, 0);
            const QColor selectedText(0, 255, 0);
            QPalette p = button.palette();
            p.setColor(QPalette::Window, bg);
            p.setColor(QPalette::Button, bg);
            p.setColor(QPalette::ButtonText, fg);
            p.setColor(QPalette::Highlight, accent);
            p.setColor(QPalette::HighlightedText, selectedText);
            button.setPalette(p);
            button.setChecked(false);
            const auto unchecked = renderButton(button);
            button.setChecked(true);
            const auto checked = renderButton(button);
            button.setEnabled(false);
            const auto disabled = renderButton(button);
            button.setEnabled(true);

            // The edge is outside the 20x20 glyph and inside the checked
            // background. Only a checked, enabled action gets the solid fill.
            const QPoint edge(2, button.height() / 2);
            QCOMPARE(checked.pixelColor(edge), accent);
            QVERIFY(unchecked.pixelColor(edge) != accent);
            QVERIFY(disabled.pixelColor(edge) != accent);

            // The selection background is red; the existing symbolic glyph
            // must be painted with HighlightedText (green), not ButtonText.
            // Detect ink without requiring platform-specific pixel coverage.
            bool hasSelectedGlyph = false;
            for (int y = 4; y < checked.height() - 4; ++y) {
                for (int x = 4; x < checked.width() - 4; ++x) {
                    const QColor pixel = checked.pixelColor(x, y);
                    if (pixel.green() > pixel.blue() + 20)
                        hasSelectedGlyph = true;
                }
            }
            QVERIFY2(hasSelectedGlyph, "Checked icon must use HighlightedText on the selected background");
        }
    }

    void destinationSelectionFillsButton()
    {
        ThemeIconButton button;
        button.setFixedSize(61, 34);
        button.setProperty(ThemeIconToolbarProperty, true);
        button.setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/edit"));
        button.setCheckable(true);
        button.show();
        button.activateWindow();
        button.setFocus(Qt::TabFocusReason);
        QTRY_VERIFY(button.hasFocus());
        button.setAttribute(Qt::WA_KeyboardFocusChange);
        const auto checkEdges = [&button](QColor expected) {
            const auto image = renderButton(button);
            for (int x = 0; x < image.width(); ++x) {
                QCOMPARE(image.pixel(x, 0), expected.rgba());
                QCOMPARE(image.pixel(x, image.height() - 1), expected.rgba());
            }
            for (int y = 0; y < image.height(); ++y) {
                QCOMPARE(image.pixel(0, y), expected.rgba());
                QCOMPARE(image.pixel(image.width() - 1, y), expected.rgba());
            }
        };
        for (const bool dark : {false, true}) {
            auto palette = button.palette();
            const QColor accent = dark ? QColor(150, 200, 255) : QColor(30, 80, 150);
            palette.setColor(QPalette::Window, dark ? Qt::black : Qt::white);
            palette.setColor(QPalette::Highlight, accent);
            button.setPalette(palette);
            button.setAttribute(Qt::WA_UnderMouse, false);
            button.setChecked(true);
            button.setProperty(ThemeIconFullSelectionProperty, false);
            QVERIFY(renderButton(button).pixelColor(0, 0) != accent);
            button.setProperty(ThemeIconFullSelectionProperty, true);
            checkEdges(accent);
            button.setAttribute(Qt::WA_UnderMouse);
            checkEdges(dark ? accent.darker(115) : accent.lighter(115));
            button.setDown(true);
            checkEdges(dark ? accent.darker(130) : accent.lighter(130));
            button.setDown(false);
            button.setEnabled(false);
            QVERIFY(renderButton(button).pixelColor(0, 0) != accent);
            button.setEnabled(true);
            button.setChecked(false);
            QVERIFY(renderButton(button).pixelColor(0, 0) != accent);
        }
    }

    void draftBadgeFitsLowerRightCorner()
    {
        ThemeIconButton button;
        button.setProperty(ThemeIconToolbarProperty, true);
        button.setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/edit"));
        // Measure the solid badge, excluding antialiased edges and native style feedback.
        auto palette = button.palette();
        palette.setColor(QPalette::Highlight, Qt::magenta);
        button.setPalette(palette);
        const QRgb fill = palette.color(QPalette::Highlight).rgba();
        for (int extent : {21, 29}) {
            auto font = QApplication::font();
            if (extent == 29) font.setStretch(200);
            button.setFont(font);
            button.setIconSize(QSize(extent, extent));
            for (int count : {1, 12, 99, 100}) {
                QSize fullBadge;
                for (int width : {80, 40}) {
                    button.resize(width, extent + 10);
                    button.setProperty(ThemeIconCountProperty, 0);
                    const auto blank = renderButton(button);
                    button.setProperty(ThemeIconCountProperty, count);
                    const auto counted = renderButton(button);
                    QRect bounds;
                    for (int y = 0; y < button.height(); ++y)
                        for (int x = 0; x < width; ++x)
                            if (counted.pixel(x, y) == fill && blank.pixel(x, y) != fill)
                                bounds |= QRect(x, y, 1, 1);
                    QVERIFY(!bounds.isEmpty());
                    QVERIFY(bounds.center().x() > width / 2);
                    QVERIFY(bounds.center().y() > button.height() / 2);
                    QVERIFY(bounds.left() < (width + extent) / 2);
                    if (width == 80) {
                        QVERIFY(bounds.left() >= width / 2 + 5);
                        fullBadge = bounds.size();
                    } else {
                        QCOMPARE(bounds.size(), fullBadge);
                    }
                }
            }
        }
    }

    void tabCloseTracksTheme()
    {
        const auto saved = qApp->palette();
        ThemeToolButton button;
        button.setProperty(ThemeTabCloseProperty, true);
        button.setAutoRaise(true);
        button.resize(26, 24);
        button.show();
        for (const auto& id : {QStringLiteral("light"), QStringLiteral("dark")}) {
            qApp->setPalette(AppearancePalette::builtinForScheme(id).widgetPalette());
            QCoreApplication::processEvents();
            button.setAttribute(Qt::WA_UnderMouse, false);
            button.setText(QString());
            const auto blank = renderButton(button);
            button.setText(QString::fromUtf8("×"));
            const auto idle = renderButton(button);
            const auto luma = changedPixelLuma(idle, blank);
            QVERIFY(id == "dark" ? luma.first > luma.second : luma.first < luma.second);
            button.setAttribute(Qt::WA_UnderMouse);
            const auto hover = renderButton(button).pixelColor(5, 12);
            button.setDown(true);
            const auto pressed = renderButton(button).pixelColor(5, 12);
            button.setDown(false);
            QVERIFY(hover.red() > hover.green());
            QVERIFY(pressed.red() - pressed.green() > hover.red() - hover.green());
            if (id == "dark")
                QVERIFY(hover.red() > idle.pixelColor(5, 12).red() + 50);
        }
        qApp->setPalette(saved);
    }

    void lowContrastToggle()
    {
        ThemeIconButton button;
        button.setFixedSize(40, 28);
        button.setProperty(ThemeIconToolbarProperty, true);
        button.setCheckable(true);
        button.setChecked(true);
        const QColor focus("#708090");
        const QScopedValueRollback<SelectionColors> restoreSelection(selectionColors());
        selectionColors().button = focus;
        const QColor hover("#dfedfe");
        selectionColors().hover = hover;
        button.setChecked(false);
        button.setAttribute(Qt::WA_UnderMouse);
        const auto hovered = renderButton(button);
        button.setDown(true);
        const auto pressed = renderButton(button);
        button.setDown(false);
        button.setAttribute(Qt::WA_UnderMouse, false);
        button.setChecked(true);
        const auto toggle = renderButton(button);
        button.setProperty(ThemeIconFullSelectionProperty, true);
        const auto destination = renderButton(button);
        selectionColors().button = QColor(100, 30, 80, 0);
        const auto transparent = renderButton(button);
        button.setChecked(false);
        const auto idle = renderButton(button);
        button.setAttribute(Qt::WA_UnderMouse);
        const auto destinationHover = renderButton(button);
        QCOMPARE(transparent.pixelColor(5, 14), idle.pixelColor(5, 14));
        QCOMPARE(hovered.pixelColor(5, 14), hover);
        QCOMPARE(hovered.pixelColor(0, 0), idle.pixelColor(0, 0));
        QCOMPARE(destinationHover.pixelColor(0, 0), hover);
        QCOMPARE(destinationHover.pixelColor(39, 27), hover);
        QCOMPARE(pressed.pixelColor(5, 14), focus);
        QCOMPARE(toggle.pixelColor(5, 14), focus);
        QCOMPARE(toggle.pixelColor(1, 14), focus);
        QCOMPARE(destination.pixelColor(0, 14), focus);
    }

    void compactButtonFeedback()
    {
        ThemeIconButton ordinary;
        ThemeIconButton toolbar;
        toolbar.setProperty(ThemeIconToolbarProperty, true);
        CompactPushButton attachment;
        attachment.setIcon(attachment.style()->standardIcon(QStyle::SP_DialogOpenButton));
        ThemeToolButton modifier;
        modifier.setText(QStringLiteral("on:"));
        QMenu calendar;
        modifier.setMenu(&calendar);
        modifier.setPopupMode(QToolButton::InstantPopup);
        ThemeToolButton header;
        header.setAutoRaise(true);
        header.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        header.setText(QStringLiteral("12"));
        for (QAbstractButton* button : QList<QAbstractButton*>{ &ordinary, &toolbar, &header, &attachment, &modifier }) {
            button->setFixedSize(64, 28);
            button->setCheckable(true);
            QPalette palette = button->palette();
            palette.setColor(QPalette::Highlight, Qt::red);
            palette.setColor(QPalette::Window, Qt::white);
            button->setPalette(palette);
            const auto sample = [&] { return renderButton(*button).pixelColor(4, 14); };
            button->setAttribute(Qt::WA_UnderMouse, false);
            const auto idle = sample();
            button->setAttribute(Qt::WA_UnderMouse);
            const auto hover = sample();
            QVERIFY(hover.green() < idle.green());
            button->setDown(true);
            QVERIFY(sample().green() < hover.green());
            button->setDown(false);
            palette.setColor(QPalette::Highlight, Qt::blue);
            palette.setColor(QPalette::Window, Qt::black);
            button->setPalette(palette);
            const auto darkHover = sample();
            QVERIFY(darkHover.blue() > darkHover.red());
            button->setAttribute(Qt::WA_UnderMouse, false);
            button->setChecked(true);
            QVERIFY(sample() != darkHover);
            button->setChecked(false);
            button->setEnabled(false);
            const auto disabled = sample();
            button->setAttribute(Qt::WA_UnderMouse);
            QCOMPARE(sample(), disabled);
        }
    }

    void toolbarMouseFocusDoesNotFillUncheckedButton()
    {
        QWidget host;
        ThemeIconButton button(&host);
        button.setFixedSize(28, 28);
        button.setIconSize(QSize(20, 20));
        button.setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/mark-all-read"));
        button.setProperty(ThemeIconToolbarProperty, true);
        button.setCheckable(true);
        QPalette palette = button.palette();
        const QColor accent(255, 0, 0);
        palette.setColor(QPalette::Highlight, accent);
        button.setPalette(palette);
        host.resize(100, 80);
        host.show();
        host.activateWindow();
        button.setFocus(Qt::MouseFocusReason);
        QCoreApplication::processEvents();
        QTRY_VERIFY(button.hasFocus());
        host.setAttribute(Qt::WA_KeyboardFocusChange, false);
        // The pointer has left the button, but focus can remain after a click.
        button.setAttribute(Qt::WA_UnderMouse, false);
        const auto focused = renderButton(button);
        host.setAttribute(Qt::WA_KeyboardFocusChange, true);
        const auto keyboard = renderButton(button);
        QVERIFY(keyboard != focused);
        QCOMPARE(keyboard.pixelColor(1, 1), focused.pixelColor(1, 1));
        QCOMPARE(keyboard.pixelColor(14, 14), focused.pixelColor(14, 14));
        button.clearFocus();
        const auto resting = renderButton(button);
        QCOMPARE(focused.pixelColor(2, 14), resting.pixelColor(2, 14));
        button.setChecked(true);
        QCOMPARE(renderButton(button).pixelColor(2, 14), accent);
    }

    void svgRasterCacheUsesFinalDeviceResolution()
    {
        const QSize logicalSize(20, 20);
        auto& cache = SvgRasterCache::instance();

        const QPixmap oneX = cache.raster(
            QStringLiteral(":/icons/link"), logicalSize, 1.0);
        const QPixmap oneAndHalfX = cache.raster(
            QStringLiteral(":/icons/link"), logicalSize, 1.5);
        const QPixmap twoX = cache.raster(
            QStringLiteral(":/icons/link"), logicalSize, 2.0);

        QVERIFY(!oneX.isNull());
        QVERIFY(!oneAndHalfX.isNull());
        QVERIFY(!twoX.isNull());
        QCOMPARE(oneX.size(), QSize(20, 20));
        QCOMPARE(oneAndHalfX.size(), QSize(30, 30));
        QCOMPARE(twoX.size(), QSize(40, 40));
        QCOMPARE(oneX.devicePixelRatioF(), qreal(1.0));
        QCOMPARE(oneAndHalfX.devicePixelRatioF(), qreal(1.5));
        QCOMPARE(twoX.devicePixelRatioF(), qreal(2.0));

        const QPixmap cachedAgain = cache.raster(
            QStringLiteral(":/icons/link"), logicalSize, 1.5);
        QCOMPARE(cachedAgain.cacheKey(), oneAndHalfX.cacheKey());
    }

    void interfaceFontPreviewResizesFormattingAndRestoresControls()
    {
        auto* options = MLOptions::instance();
        const QFont original = QApplication::font();
        const QString saved = options->value<QString>(INTERFACE_FONT);
        const auto restore = qScopeGuard([=] {
            options->setValue<QString>(INTERFACE_FONT, saved);
            QApplication::setFont(original);
        });
        const auto preview = [=](int points) {
            QFont font = original;
            font.setPointSize(points);
            QApplication::setFont(font);
            options->setValue<QString>(INTERFACE_FONT, font.toString());
            QCoreApplication::processEvents();
        };
        preview(9);
        QWidget toolbar;
        toolbar.setObjectName(QStringLiteral("formattingToolbar"));
        auto* layout = new QHBoxLayout(&toolbar);
        ThemeIconButton bold(&toolbar);
        bold.setObjectName(QStringLiteral("formatBoldButton"));
        bold.setText(QStringLiteral("B"));
        layout->addWidget(&bold);
        ThemeIconButton link(&toolbar);
        link.setObjectName(QStringLiteral("formatLinkButton"));
        layout->addWidget(&link);
        ThemeIconButton action;
        sizeInterfaceAction(&action, 19, {30, 30});
        trackFormattingToolbar(&toolbar);
        toolbar.show();
        QCoreApplication::processEvents();
        const QSize small = bold.minimumSize();
        const QSize glyph = link.iconSize();
        const QSize control = action.size();
        preview(26);
        QCOMPARE(bold.font().pointSize(), 26);
        QVERIFY(bold.font().bold());
        QVERIFY(bold.minimumHeight() > small.height());
        QVERIFY(link.iconSize().width() > glyph.width());
        QVERIFY(action.width() > control.width());
        preview(9);
        QCOMPARE(bold.minimumSize(), small);
        QCOMPARE(link.iconSize(), glyph);
        QCOMPARE(action.size(), control);
    }

    void formattingToolbarRowsContainFullButtonsWithNativeLayoutMargins()
    {
        NativeButtonMarginsStyle style(QStringLiteral("Fusion"));
        QWidget host;
        host.resize(600, 400);
        QWidget toolbar(&host);
        toolbar.setObjectName(QStringLiteral("formattingToolbar"));
        auto* originalLayout = new QHBoxLayout(&toolbar);
        originalLayout->setContentsMargins(0, 0, 0, 0);
        originalLayout->setSpacing(1);

        auto* bold = new ThemeIconButton(&toolbar);
        bold->setObjectName(QStringLiteral("formatBoldButton"));
        bold->setText(QStringLiteral("B"));
        originalLayout->addWidget(bold);

        auto* link = new ThemeIconButton(&toolbar);
        link->setObjectName(QStringLiteral("formatLinkButton"));
        originalLayout->addWidget(link);
        bold->setStyle(&style);
        link->setStyle(&style);

        host.show();
        QCoreApplication::processEvents();
        auto* flow = toolbar.layout();
        QVERIFY(flow->hasHeightForWidth());

        // The floating/docked panel sets the toolbar height from this exact
        // height-for-width result. Both text and SVG buttons must fit inside
        // it, including the last row when the formatting actions wrap.
        const int wide = bold->width() + link->width() + flow->spacing();
        const int narrow = std::max(bold->width(), link->width());
        for (int width : {wide, narrow}) {
            toolbar.setFixedWidth(width);
            toolbar.setFixedHeight(flow->heightForWidth(width));
            flow->setGeometry(toolbar.rect());
            QCoreApplication::processEvents();

            QVERIFY(toolbar.rect().contains(bold->geometry()));
            QVERIFY(toolbar.rect().contains(link->geometry()));
            QVERIFY(!bold->geometry().intersects(link->geometry()));
            const bool wrapped = width == narrow;
            QCOMPARE(link->y() > bold->y(), wrapped);
            QCOMPARE(toolbar.height(), wrapped
                ? bold->height() + flow->spacing() + link->height()
                : std::max(bold->height(), link->height()));
        }
    }

    void narrowFormattingToolbarWrapsWithoutOverlap()
    {
        QWidget toolbar;
        toolbar.setObjectName(QStringLiteral("formattingToolbar"));
        toolbar.resize(58, 100);

        auto* originalLayout = new QHBoxLayout(&toolbar);
        originalLayout->setContentsMargins(0, 0, 0, 0);
        originalLayout->setSpacing(1);

        auto makeButton = [&toolbar, originalLayout](const QString& name,
                                                     const QString& text) {
            auto* button = new ThemeIconButton(&toolbar);
            button->setObjectName(name);
            button->setText(text);
            originalLayout->addWidget(button);
            return button;
        };

        ThemeIconButton* first = makeButton(
            QStringLiteral("formatBoldButton"), QStringLiteral("B"));
        ThemeIconButton* second = makeButton(
            QStringLiteral("formatItalicButton"), QStringLiteral("I"));
        ThemeIconButton* third = makeButton(
            QStringLiteral("formatStrikeButton"), QStringLiteral("S"));

        toolbar.show();
        QCoreApplication::processEvents();
        toolbar.layout()->setGeometry(toolbar.rect());
        QCoreApplication::processEvents();

        QVERIFY(toolbar.layout()->hasHeightForWidth());
        QVERIFY(toolbar.sizePolicy().hasHeightForWidth());

        // Font metrics differ slightly between the Qt 5 and Qt 6 CI images.
        // At this deliberately narrow width Qt 6 can fit two 28px controls on
        // the first row, while Qt 5 may legitimately wrap after every control.
        // The layout contract is therefore non-overlap plus monotonic wrapping,
        // not a particular number of controls on row one.
        QVERIFY(second->geometry().y() >= first->geometry().y());
        QVERIFY(third->geometry().y() >= second->geometry().y());
        QVERIFY(second->geometry().y() > first->geometry().y()
                || third->geometry().y() > first->geometry().y());
        QVERIFY(!first->geometry().intersects(second->geometry()));
        QVERIFY(!first->geometry().intersects(third->geometry()));
        QVERIFY(!second->geometry().intersects(third->geometry()));
    }
};

QTEST_MAIN(ThemeIconWidgetsTest)
#include "ThemeIconWidgetsTest.moc"
