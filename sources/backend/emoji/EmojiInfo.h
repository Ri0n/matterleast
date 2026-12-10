/**
 * @file EmojiInfo.h
 * @brief Immutable generated built-in emoji lookup
 * @author Lyubomir Filipov
 * @date Dec 30, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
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
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <QVector>
#include <QStringList>

#include <optional>
#include "EmojiDefs.h"

namespace Mattermost {

class EmojiInfo {
public:
    EmojiInfo() = delete;

    /**
     * Resolve an emoji presentation by its Mattermost name.
     *
     * Runtime custom emoji deliberately live outside this immutable registry.
     */
    static std::optional<Emoji> resolveBuiltInByName(const QString& emojiName);

    // Canonical built-in name for an exact Unicode grapheme; empty if unknown.
    static QString builtInNameForUnicode(const QString& glyph);
    static QStringList matchingNames(const QString& prefix, int limit);

    static QVector<Emoji> getAllBuiltInEmojis(
        uint32_t category, uint32_t skinTone);

    /**
     * Return all selectable skin-tone variants for a skin-variadic built-in.
     *
     * Names use the requested Mattermost base name plus the wire suffix, so the
     * returned Emoji can be emitted directly by the picker without introducing
     * another identity layer. Non-variadic emoji return an empty vector.
     */
    static QVector<Emoji> skinToneVariantsByName(const QString& emojiName);
    // Real neutral/male/female family, in that order, or empty.
    static QStringList genderFamily(const QString& baseName);
    // Apply preference only to neutral choices; exact gendered names stay exact.
    static QString preferredGenderName(const QString& baseName, int gender);
};

} /* namespace Mattermost */
