/**
 * @file EmojiInfo.cpp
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

#include "EmojiInfo.h"

#include <algorithm>

#include <QDebug>
#include <QHash>

namespace Mattermost {

extern QVector<Emoji> emojiVecNoSkinVariadic[EmojiCategory::COUNT];
extern QVector<SkinVariadicEmoji> emojiVecSkinVariadic;
extern QHash<QString, EmojiMapEntry> emojiMap;

/**
 * Search for a skin tone string in the emoji name. Remove it, when performing lookup,
 * because emoji names are stored without the skin tone. All skin tone emojis are in an array and
 * the lookup is performed without the skin tone name.
 *
 * Also, the skin tone lookup order is changed, so that searching for 'light' will not find 'medium_light'
 */
static QString skinTonelookup[] {"", "medium_light", "medium_dark", "light", "medium", "dark"};
static const uint16_t skinToneLookupMap[] {
		EmojiSkinTone::none,
		EmojiSkinTone::mediumLight,
		EmojiSkinTone::mediumDark,
		EmojiSkinTone::light,
		EmojiSkinTone::medium,
		EmojiSkinTone::dark,
};

namespace {

std::optional<Emoji> resolveBuiltinEmoji(const EmojiMapEntry& entry, uint16_t skinTone)
{
    if (entry.kind == EmojiMapEntry::Kind::nonSkinVariadic) {
        if (skinTone != EmojiSkinTone::none
            || entry.category >= EmojiCategory::COUNT) {
            return std::nullopt;
        }

        const auto& emojis = emojiVecNoSkinVariadic[entry.category];
        const int index = static_cast<int>(entry.index);
        if (index >= emojis.size()) {
            return std::nullopt;
        }
        return emojis[index];
    }

    const int index = static_cast<int>(entry.index);
    if (entry.kind != EmojiMapEntry::Kind::skinVariadic
        || index >= emojiVecSkinVariadic.size()
        || skinTone >= EmojiSkinTone::COUNT) {
        return std::nullopt;
    }

    const SkinVariadicEmoji& variadicEmoji = emojiVecSkinVariadic[index];
    if (skinTone >= variadicEmoji.unicodeString.size()) {
        return std::nullopt;
    }

    const QString emojiName =
        variadicEmoji.name + EmojiSkinTone::nameString[skinTone];
    return Emoji {emojiName, variadicEmoji.unicodeString[skinTone]};
}

} // namespace

std::optional<Emoji> EmojiInfo::resolveBuiltInByName(const QString& emojiName)
{
    QString lookupName = emojiName;
    uint16_t skinTone = EmojiSkinTone::none;
    for (uint16_t i = 1; i < EmojiSkinTone::COUNT; ++i) {
        const QString suffix = QStringLiteral("_")
            + skinTonelookup[i]
            + QStringLiteral("_skin_tone");
        if (lookupName.endsWith(suffix)) {
            lookupName.chop(suffix.size());
            skinTone = skinToneLookupMap[i];
            break;
        }
    }

    const auto it = emojiMap.constFind(lookupName);
    if (it == emojiMap.cend()) {
        return std::nullopt;
    }

    return resolveBuiltinEmoji(it.value(), skinTone);
}

QVector<Emoji> EmojiInfo::skinToneVariantsByName(const QString& emojiName)
{
    QString lookupName = emojiName;
    for (uint16_t i = 1; i < EmojiSkinTone::COUNT; ++i) {
        const QString suffix = QStringLiteral("_")
            + skinTonelookup[i]
            + QStringLiteral("_skin_tone");
        if (lookupName.endsWith(suffix)) {
            lookupName.chop(suffix.size());
            break;
        }
    }

    const auto it = emojiMap.constFind(lookupName);
    if (it == emojiMap.cend()
        || it.value().kind != EmojiMapEntry::Kind::skinVariadic) {
        return {};
    }

    const int index = static_cast<int>(it.value().index);
    if (index < 0 || index >= emojiVecSkinVariadic.size()) {
        return {};
    }

    const SkinVariadicEmoji& variadicEmoji = emojiVecSkinVariadic[index];
    const int count = std::min(
        static_cast<int>(EmojiSkinTone::COUNT),
        static_cast<int>(variadicEmoji.unicodeString.size()));

    QVector<Emoji> variants;
    variants.reserve(count);
    for (int tone = 0; tone < count; ++tone) {
        variants.push_back(Emoji {
            lookupName + EmojiSkinTone::nameString[tone],
            variadicEmoji.unicodeString[tone],
        });
    }
    return variants;
}

QStringList EmojiInfo::matchingNames(const QString& prefix, int limit)
{
    if (prefix.isEmpty() || limit <= 0)
        return {};
    // Build a name-only index once. Do not allocate Emoji presentations or
    // walk the whole catalog for every keystroke.
    static const QStringList names = [] {
        QStringList result;
        for (int category = 0; category < EmojiCategory::COUNT; ++category)
            for (const auto& emoji : getAllBuiltInEmojis(category, EmojiSkinTone::none))
                result.append(emoji.name);
        result.removeDuplicates();
        std::sort(result.begin(), result.end());
        return result;
    }();
    const QString query = prefix.toLower();
    QStringList result;
    auto it = std::lower_bound(names.cbegin(), names.cend(), query);
    for (; it != names.cend() && it->startsWith(query) && result.size() < limit; ++it)
        result.append(*it);
    return result;
}

QString EmojiInfo::builtInNameForUnicode(const QString& glyph)
{
    static const QHash<QString, QString> names = [] {
        QHash<QString, QString> result;
        const auto add = [&result](const QString& value, const QString& name) {
            const QString key = value.trimmed();
            if (!key.isEmpty() && !key.contains(QStringLiteral("<img"))
                && !result.contains(key)) {
                result.insert(key, name);
            }
        };
        for (int category = 0; category < EmojiCategory::COUNT; ++category) {
            if (category == EmojiCategory::custom)
                continue;
            for (const auto& emoji : emojiVecNoSkinVariadic[category])
                add(emoji.unicodeString, emoji.name);
        }
        for (const auto& emoji : emojiVecSkinVariadic) {
            const int count = std::min(static_cast<int>(EmojiSkinTone::COUNT),
                                       static_cast<int>(emoji.unicodeString.size()));
            for (int tone = 0; tone < count; ++tone)
                add(emoji.unicodeString[tone], emoji.name + EmojiSkinTone::nameString[tone]);
        }
        return result;
    }();
    return names.value(glyph);
}

QStringList EmojiInfo::genderFamily(const QString& baseName)
{
    // Build once from the generated wire catalog, not a second short-name
    // dictionary. Ignore VS16 when identifying equivalent Unicode sequences.
    static const auto families = [] {
        const auto normalized = [](QString glyph) {
            glyph.remove(QChar(0xfe0f));
            return glyph;
        };
        QHash<QString, QString> names;
        for (const auto& emoji : emojiVecSkinVariadic) {
            if (!emoji.unicodeString.isEmpty() && !emoji.unicodeString.first().isEmpty())
                names.insert(normalized(emoji.unicodeString.first()), emoji.name);
        }
        QHash<QString, QStringList> result;
        const auto person = QString::fromUtf8("🧑");
        const auto man = QString::fromUtf8("👨");
        const auto woman = QString::fromUtf8("👩");
        const auto maleSign = QString::fromUtf8("‍♂");
        const auto femaleSign = QString::fromUtf8("‍♀");
        for (const auto& emoji : emojiVecSkinVariadic) {
            if (emoji.unicodeString.isEmpty())
                continue;
            const auto glyph = normalized(emoji.unicodeString.first());
            if (glyph.isEmpty() || glyph.startsWith(man) || glyph.startsWith(woman)
                || glyph.contains(maleSign) || glyph.contains(femaleSign))
                continue;
            QString male, female;
            if (glyph.startsWith(person)) {
                male = names.value(man + glyph.mid(person.size()));
                female = names.value(woman + glyph.mid(person.size()));
            } else {
                male = names.value(glyph + maleSign);
                female = names.value(glyph + femaleSign);
            }
            if (male.isEmpty() || female.isEmpty() || male == female
                || male == emoji.name || female == emoji.name)
                continue;
            const QStringList family{emoji.name, male, female};
            for (const auto& member : family)
                result.insert(member, family);
        }
        return result;
    }();
    return families.value(baseName);
}

QString EmojiInfo::preferredGenderName(const QString& baseName, int gender)
{
    if (gender <= EmojiGender::none || gender >= EmojiGender::COUNT)
        return baseName;
    const auto family = genderFamily(baseName);
    return !family.isEmpty() && family.first() == baseName ? family.at(gender) : baseName;
}

QVector<Emoji> EmojiInfo::getAllBuiltInEmojis(uint32_t category, uint32_t skinTone)
{
    if (category >= EmojiCategory::COUNT || skinTone >= EmojiSkinTone::COUNT) {
        return {};
    }

    QVector<Emoji> result(emojiVecNoSkinVariadic[category]);

    if (category == EmojiCategory::people) {
        for (const auto& emoji : emojiVecSkinVariadic) {
            if (skinTone < static_cast<uint32_t>(emoji.unicodeString.size())) {
                result.push_back(Emoji {emoji.name, emoji.unicodeString[skinTone]});
            }
        }
    }

    return result;
}

} /* namespace Mattermost */