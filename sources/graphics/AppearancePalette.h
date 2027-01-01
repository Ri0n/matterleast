// SPDX-License-Identifier: MIT
#pragma once

#include <cmath>
#include <algorithm>

#include <QColor>
#include <QJsonArray>
#include <QPalette>
#include <QString>
#include <QVector>
#include "options/AppearanceCatalog.h"

namespace Mattermost {

// Shared color roles only. Neither Qt Widgets nor Qt Quick owns this policy.
struct AppearancePalette {
    struct ThreadColors {
        QVector<QColor> accents = QVector<QColor>(12);
        bool randomHues = true;
        qreal opacity = 18.0 / 255;

        QColor tint(QColor color) const
        {
            color.setAlphaF(opacity);
            return color;
        }

        QColor composerBackground(const QString& root, const QPalette& palette) const
        {
            const auto threadAccent = accentFor(root, palette);
            const auto base = palette.color(QPalette::Window);
            const auto blend = [](int background, int foreground) {
                return (background * 237 + foreground * 18 + 127) / 255;
            };
            return QColor(blend(base.red(), threadAccent.red()), blend(base.green(), threadAccent.green()),
                          blend(base.blue(), threadAccent.blue()));
        }

        static QColor defaultFixedAccent(const QColor& base)
        {
            return generatedAccent(215, base);
        }

        static QColor generatedAccent(int hue, const QColor& base)
        {
            // Average saturation and value of the original dark and light palettes.
            return (base.lightness() < 128 ? QColor::fromHsv(hue, 123, 248)
                                           : QColor::fromHsv(hue, 221, 180)).toRgb();
        }

        QColor color(std::size_t index, const QColor& base) const
        {
            if (index < static_cast<std::size_t>(accents.size()) && accents[static_cast<int>(index)].isValid()) return accents[static_cast<int>(index)];
            static constexpr QRgb light[] = {
                0x2563eb, 0x9333ea, 0x047857, 0xb45309, 0xbe185d, 0x0e7490,
                0x4f46e5, 0xb91c1c, 0x4d7c0f, 0xc2410c, 0x7e22ce, 0x0f766e};
            static constexpr QRgb dark[] = {
                0x93c5fd, 0xd8b4fe, 0x6ee7b7, 0xfcd34d, 0xf9a8d4, 0x67e8f9,
                0xa5b4fc, 0xfca5a5, 0xbef264, 0xfdba74, 0xe879f9, 0x5eead4};
            if (index < 12) return QColor::fromRgb((base.lightness() < 128 ? dark : light)[index]);
            return generatedAccent(static_cast<int>(index * 360 / qMax(1, accents.size())), base);
        }

        QColor accentFor(const QString& root, const QPalette& palette) const
        {
            quint32 hash = 2166136261u;
            for (QChar ch : root) hash = (hash ^ ch.unicode()) * 16777619u;
            if (!randomHues)
                return accents.isEmpty() ? generatedAccent(static_cast<int>(hash % 360), palette.color(QPalette::Base))
                    : color(hash % static_cast<std::size_t>(accents.size()), palette.color(QPalette::Base));

            // MurmurHash3 finalizer disperses similar IDs before hue selection.
            hash ^= hash >> 16;
            hash *= 0x85ebca6bu;
            hash ^= hash >> 13;
            hash *= 0xc2b2ae35u;
            hash ^= hash >> 16;
            return generatedAccent(static_cast<int>(hash % 360), palette.color(QPalette::Base));
        }
    };

    QColor window, surface, header, headerText, text, muted, placeholder,
        link, accent, accentText, divider, avatar;
    struct ChatDecoration {
        QColor background, incoming, outgoing;
        qreal patternOpacity;
    } chat;
    ThreadColors threads{};
    QColor unreadChannel = text;
    QColor sidebarBackground = chat.background;
    QColor sidebarText = text;
    QColor sidebarHeader = window;
    QColor sidebarHeaderText = headerText;

    QColor hover = {}, selection = {};
    bool lowContrastFocus = false;

    static QString colorName(const QColor& color)
    {
        return color.name(color.alpha() == 255 ? QColor::HexRgb : QColor::HexArgb);
    }

    QJsonObject toEntry(const QString& name, bool dark) const
    {
        QJsonObject colors, decoration;
        using Group = AppearanceCatalog::ColorGroup;
        AppearanceCatalog::visitColors([&](Group group, const char* key, const char*, auto field) {
            (group == Group::Chat ? decoration : colors).insert(key, field(*this).name());
        });
        if (hover.isValid() && selection.isValid()) {
            colors.insert("hover", colorName(hover));
            colors.insert("selection", colorName(selection));
            colors.insert("lowContrastFocus", lowContrastFocus);
        }
        decoration.insert("patternOpacity", chat.patternOpacity);
        decoration.insert("randomThreadColors", threads.randomHues);
        if (!threads.accents.isEmpty() && threads.accents.front().isValid()) {
            QJsonArray accents;
            for (const auto& color : threads.accents) accents.append(color.name());
            decoration.insert("threadAccents", accents);
        }
        if (threads.opacity != ThreadColors{}.opacity)
            decoration.insert("threadBackgroundOpacity", threads.opacity);
        return {{"name", name}, {"dark", dark}, {"colors", colors}, {"chat", decoration}};
    }

    static AppearancePalette fromEntry(const QJsonObject& entry)
    {
        auto result = builtinForScheme(QStringLiteral("dark"));
        if (!AppearanceCatalog::validEntry(entry))
            return result;
        const auto colors = entry.value("colors").toObject();
        const auto decoration = entry.value("chat").toObject();
        using Group = AppearanceCatalog::ColorGroup;
        AppearanceCatalog::visitColors([&](Group group, const char* key, const char*, auto field) {
            const auto& source = group == Group::Chat ? decoration : colors;
            field(result) = QColor(source.value(key).toString());
        });
        result.hover = QColor(colors.value("hover").toString());
        result.selection = QColor(colors.value("selection").toString());
        result.lowContrastFocus = colors.value("lowContrastFocus").toBool();
        if (!result.sidebarBackground.isValid()) result.sidebarBackground = result.chat.background;
        if (!result.sidebarHeader.isValid()) result.sidebarHeader = result.header;
        if (!result.sidebarText.isValid())
            result.sidebarText = receiptColor(result.text, result.sidebarBackground);
        if (!result.sidebarHeaderText.isValid())
            result.sidebarHeaderText = receiptColor(result.headerText, result.sidebarHeader);
        if (!result.unreadChannel.isValid()) result.unreadChannel = result.sidebarText;
        const auto accents = decoration.value("threadAccents").toArray();
        result.threads.accents.clear();
        result.threads.randomHues = decoration.value("randomThreadColors").toBool(accents.isEmpty());
        for (int i = 0; i < accents.size(); ++i)
            result.threads.accents.push_back(QColor(accents.at(i).toString()));
        result.threads.opacity = decoration.value("threadBackgroundOpacity").toDouble(result.threads.opacity);
        result.chat.patternOpacity = decoration.value("patternOpacity").toDouble();
        return result;
    }

    static AppearancePalette forScheme(const QString& scheme)
    {
        const auto entry = AppearanceCatalog::current().entry(scheme);
        return entry.isEmpty() ? builtinForScheme(scheme) : fromEntry(entry);
    }

    static AppearancePalette mobileForScheme(const QString& scheme)
    {
        const auto entry = AppearanceCatalog::current().entry(scheme);
        return entry.isEmpty() ? preset(scheme) : fromEntry(entry);
    }

    static AppearancePalette builtinForScheme(const QString& scheme)
    {
        auto colors = preset(scheme);
        // Desktop joins document tabs and toolbars to the window. Quick keeps
        // its original header color. Explicit custom headers apply to both.
        colors.header = colors.window;
        return colors;
    }

private:
    static AppearancePalette preset(const QString& scheme)
    {
        if (scheme == QLatin1String("nordic")) {
            return {
                QColor("#202E3D"), QColor("#202E3D"), QColor("#26394A"), QColor("#E5EDF4"), QColor("#E5EDF4"), QColor("#9CAFC0"), QColor("#71889B"), QColor("#A2CDDA"), QColor("#417990"), QColor("#ffffff"), QColor("#354A5D"), QColor("#83BCCF"),
                {QColor("#192531"), QColor("#304353"), QColor("#28556D"), 0.16}
            };
        }
        if (scheme == QLatin1String("forest")) {
            return {
                QColor("#233830"), QColor("#233830"), QColor("#294438"), QColor("#E5F0E8"), QColor("#E5F0E8"), QColor("#A2BDAA"), QColor("#789987"), QColor("#B4DDBE"), QColor("#407C5C"), QColor("#ffffff"), QColor("#395346"), QColor("#9ACBA6"),
                {QColor("#192D26"), QColor("#30473D"), QColor("#36644E"), 0.16}
            };
        }
        if (scheme == QLatin1String("twilight")) {
            return {
                QColor("#17212B"), QColor("#17212B"), QColor("#242F3D"), QColor("#E5EDF4"), QColor("#E5EDF4"), QColor("#BCCBD8"), QColor("#B5C5D4"), QColor("#85C9FF"), QColor("#3675AA"), QColor("#ffffff"), QColor("#304050"), QColor("#5EB5F7"),
                // Cool dark-blue surfaces retain the shared chat wallpaper.
                {QColor("#0E1621"), QColor("#182533"), QColor("#2B5278"), 0.16}
            };
        }
        if (scheme == QLatin1String("amber-dusk")) {
            AppearancePalette colors{
                QColor("#1c1f26"), QColor("#313542"), QColor("#1c1f26"), QColor("#d9d1c9"), QColor("#d9d1c9"), QColor("#b3aca6"),
                QColor("#a19b96"), QColor("#82a2d9"), QColor("#d9b445"), QColor("#181b21"), QColor("#414656"), QColor("#4e5468"),
                {QColor("#242730"), QColor("#313542"), QColor("#414656"), 0.0}
            };
            colors.sidebarBackground = colors.window;
            colors.unreadChannel = QColor("#92bf8e");
            colors.lowContrastFocus = true;
            colors.hover = QColor("#1a9cadd6");
            colors.selection = colors.surface;
            colors.threads.randomHues = false;
            colors.threads.opacity = 0.07;
            colors.threads.accents = {
                QColor("#82a2d9"), QColor("#92bf8e"), QColor("#b394de"), QColor("#f5a97f"), QColor("#4cbaa4"),
                QColor("#d68fb8"), QColor("#b1b6e2"), QColor("#e07f7f"), QColor("#d9b445"), QColor("#e1b9b9")
            };
            return colors;
        }
        if (scheme == QLatin1String("lagoon")) {
            return {
                QColor("#D8EBE9"), QColor("#D8EBE9"), QColor("#CEE5E2"), QColor("#23433F"), QColor("#23433F"), QColor("#587B75"), QColor("#5B7974"), QColor("#1A625E"), QColor("#287C77"), QColor("#ffffff"), QColor("#A9CECA"), QColor("#287C77"),
                {QColor("#E5F1EF"), QColor("#F8FDFC"), QColor("#B8DFD7"), 0.10}
            };
        }
        if (scheme == QLatin1String("sandstone")) {
            return {
                QColor("#E8DFD1"), QColor("#E8DFD1"), QColor("#E8DCC9"), QColor("#4B3B2D"), QColor("#4B3B2D"), QColor("#88735E"), QColor("#78634F"), QColor("#794923"), QColor("#94613B"), QColor("#ffffff"), QColor("#C7B49A"), QColor("#94613B"),
                {QColor("#F2EBE0"), QColor("#FFF9F0"), QColor("#E6CFAD"), 0.10}
            };
        }
        if (scheme == QLatin1String("lavender")) {
            return {
                QColor("#E2DEEF"), QColor("#E2DEEF"), QColor("#DCD5EC"), QColor("#433650"), QColor("#433650"), QColor("#827290"), QColor("#756582"), QColor("#6B4597"), QColor("#7958A5"), QColor("#ffffff"), QColor("#C6B9D9"), QColor("#7958A5"),
                {QColor("#F0EDF6"), QColor("#FCFAFF"), QColor("#DDD0EF"), 0.10}
            };
        }
        if (scheme == QLatin1String("light") || scheme == QLatin1String("builtin-light")) {
            return {
                QColor("#f0f5f1"), QColor("#ffffff"), QColor("#dcece3"), QColor("#203b31"),
                QColor("#20352e"), QColor("#536c61"), QColor("#6a8176"),
                QColor("#17644e"), QColor("#22785d"), QColor("#ffffff"), QColor("#b8cec1"),
                QColor("#d1e6da"),
                {QColor("#e4eee7"), QColor("#ffffff"), QColor("#c9e9d6"), 0.12}
            };
        }
        return {
            QColor("#15212d"), QColor("#203442"), QColor("#1d3548"), QColor("#f2f7fa"),
            QColor("#f2f7fa"), QColor("#b7ced9"), QColor("#788d9e"),
            QColor("#94d9ef"), QColor("#2284a9"), QColor("#f2f7fa"), QColor("#365163"),
            QColor("#3b6578"),
            {QColor("#152532"), QColor("#2b3e4d"), QColor("#215d75"), 0.18}
        };
    }

public:
    static qreal contrastRatio(const QColor& first, const QColor& second)
    {
        const auto luminance = [](const QColor& color) {
            const auto linear = [](qreal value) {
                return value <= 0.04045 ? value / 12.92
                    : std::pow((value + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
                + 0.0722 * linear(color.blueF());
        };
        const auto a = luminance(first);
        const auto b = luminance(second);
        return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
    }

    // Small, thin receipt marks need a foreground color, not the background
    // accent used for selected buttons. Preserve the preferred hue whenever
    // possible and adjust it only enough to contrast with the actual bubble.
    static QColor receiptColor(QColor preferred, const QColor& background)
    {
        preferred.setAlpha(255);
        constexpr qreal minimumContrast = 4.5;
        if (contrastRatio(preferred, background) >= minimumContrast)
            return preferred;
        const QColor white(Qt::white), black(Qt::black);
        const QColor target = contrastRatio(white, background) > contrastRatio(black, background)
            ? white : black;
        for (int i = 1; i < 32; ++i) {
            const qreal amount = i / 32.0;
            const QColor adjusted = QColor::fromRgbF(
                preferred.redF() * (1 - amount) + target.redF() * amount,
                preferred.greenF() * (1 - amount) + target.greenF() * amount,
                preferred.blueF() * (1 - amount) + target.blueF() * amount);
            if (contrastRatio(adjusted, background) >= minimumContrast)
                return adjusted;
        }
        return target;
    }

    QPalette widgetPalette() const
    {
        QPalette result(window);
        result.setColor(QPalette::Window, window);
        result.setColor(QPalette::Base, surface);
        result.setColor(QPalette::AlternateBase, chat.incoming);
        result.setColor(QPalette::Button, surface);
        result.setColor(QPalette::ToolTipBase, header);
        for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
            result.setColor(role, text);
        result.setColor(QPalette::ToolTipText, headerText);
        result.setColor(QPalette::Highlight, accent);
        result.setColor(QPalette::HighlightedText, accentText);
        result.setColor(QPalette::Link, link);
        result.setColor(QPalette::LinkVisited, link);
        result.setColor(QPalette::Mid, divider);
        result.setColor(QPalette::Dark, divider);
        result.setColor(QPalette::Shadow, divider.darker(150));
        result.setColor(QPalette::Light, surface.lighter(115));
        result.setColor(QPalette::Midlight, surface.lighter(108));
        result.setColor(QPalette::BrightText, accentText);
#if QT_VERSION >= QT_VERSION_CHECK(5, 12, 0)
        result.setColor(QPalette::PlaceholderText, placeholder);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        result.setColor(QPalette::Accent, accent);
#endif
        for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText,
                          QPalette::ToolTipText, QPalette::Link, QPalette::LinkVisited})
            result.setColor(QPalette::Disabled, role, muted);
        return result;
    }
};

} // namespace Mattermost
