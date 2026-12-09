// SPDX-License-Identifier: MIT
#pragma once

#include <QColor>
#include <QPalette>
#include <QString>

namespace Mattermost {

// Shared color roles only. Neither Qt Widgets nor Qt Quick owns this policy.
struct AppearancePalette {
    QColor window, surface, header, headerText, text, muted, placeholder,
        link, accent, accentText, divider, avatar;
    struct ChatDecoration {
        QColor background, incoming, outgoing;
        qreal patternOpacity;
    } chat;

    static AppearancePalette forScheme(const QString& scheme)
    {
        if (scheme == QLatin1String("light")) {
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
