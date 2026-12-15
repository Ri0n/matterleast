// SPDX-License-Identifier: MIT
#pragma once

#include <QCoreApplication>
#include <QVariantMap>
#include <QString>
#include <array>

namespace Mattermost {

enum class SoundEvent { None, Message, Favorite, Mention, PersonalMention, KTalk, Sent, Ring, Missed, Declined };

struct SoundEventOption {
    SoundEvent event;
    const char* key;
    const char* pathKey;
    const char* title;
    const char* defaultMode;
};

inline constexpr char SoundThemeKey[] = "sounds/theme";
inline constexpr char SoundVolumeKey[] = "sounds/volume";

// PersonalMention is reserved until the server distinguishes mention sources.
// Never guess a direct mention from rendered text.
inline constexpr std::array<SoundEventOption, 8> SoundEvents {{
    {SoundEvent::Message, "sounds/message", "sounds/messageFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Incoming message"), "theme"},
    {SoundEvent::Favorite, "sounds/favorite", "sounds/favoriteFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Favorite conversation"), "theme"},
    {SoundEvent::Mention, "sounds/mention", "sounds/mentionFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Mention"), "theme"},
    {SoundEvent::KTalk, "sounds/ktalk", "sounds/ktalkFile", QT_TRANSLATE_NOOP("ApplicationSettings", "KTalk meeting"), "theme"},
    {SoundEvent::Sent, "sounds/sent", "sounds/sentFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Message sent"), "none"},
    {SoundEvent::Ring, "sounds/ring", "sounds/ringFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Incoming call"), "theme"},
    {SoundEvent::Missed, "sounds/missed", "sounds/missedFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Missed call"), "none"},
    {SoundEvent::Declined, "sounds/declined", "sounds/declinedFile", QT_TRANSLATE_NOOP("ApplicationSettings", "Call declined"), "theme"},
}};

// Called only AFTER admission by AccountNotifications. Never opens a new
// eligibility path. One classification even when several flags overlap.
inline SoundEvent notificationSoundEvent(bool ktalk, bool personal, bool mention, bool favorite)
{
    if (ktalk) return SoundEvent::KTalk;
    if (personal && mention) return SoundEvent::PersonalMention;
    if (mention) return SoundEvent::Mention;
    if (favorite) return SoundEvent::Favorite;
    return SoundEvent::Message;
}

inline const SoundEventOption* soundEventOption(SoundEvent event)
{
    for (const auto& item : SoundEvents)
        if (item.event == event) return &item;
    return nullptr;
}

struct SoundChoice {
    enum Kind { Silent, Native, Tone, File } kind = Silent;
    SoundEvent event = SoundEvent::None;
    QString file;
    int volume = 45;
    bool soft = false;
};

inline SoundChoice resolveSound(SoundEvent event, const QVariantMap& values)
{
    if (event == SoundEvent::PersonalMention)
        event = SoundEvent::Mention;
    const auto* option = soundEventOption(event);
    if (!option) return {};
    SoundChoice result;
    result.event = event;
    result.volume = qBound(0, values.value(SoundVolumeKey, 45).toInt(), 100);
    if (!result.volume) return result;
    const auto mode = values.value(option->key, QString::fromLatin1(option->defaultMode)).toString();
    if (mode == QLatin1String("none")) return result;
    if (mode == QLatin1String("custom")) {
        result.file = values.value(option->pathKey).toString();
        if (!result.file.isEmpty()) result.kind = SoundChoice::File;
        return result;
    }
    if (mode != QLatin1String("theme")) return result;
    const auto theme = values.value(SoundThemeKey, QStringLiteral("system")).toString();
    if (theme == QLatin1String("silent")) return result;
    // Preserve the existing ringtone even in the system theme.
    if (event == SoundEvent::Ring && theme == QLatin1String("system")) {
        result.kind = SoundChoice::File;
        result.file = QStringLiteral(":/sounds/incoming-call.wav");
    } else if (theme == QLatin1String("system")
               && event != SoundEvent::Sent && event != SoundEvent::Missed
               && event != SoundEvent::Declined) {
        result.kind = SoundChoice::Native;
    } else {
        result.kind = SoundChoice::Tone;
        result.soft = theme == QLatin1String("soft");
    }
    return result;
}

} // namespace Mattermost
