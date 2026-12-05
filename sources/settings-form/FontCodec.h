// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>

namespace SettingsForm {

// Optional graphical adapter. The core form stores strings and does not link Gui.
class FontCodec final : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    Q_INVOKABLE QFont decode(const QString& value, bool familyOnly) const
    {
        auto font = familyOnly ? QFontDatabase::systemFont(QFontDatabase::FixedFont)
                               : QGuiApplication::font();
        if (familyOnly) {
            if (!value.isEmpty()) font.setFamily(value);
        } else {
            QFont parsed;
            if (!value.isEmpty() && parsed.fromString(value)) font = parsed;
        }
        return font;
    }
    Q_INVOKABLE QString encode(const QFont& font, bool familyOnly) const
    {
        return familyOnly ? font.family() : font.toString();
    }
};

} // namespace SettingsForm
