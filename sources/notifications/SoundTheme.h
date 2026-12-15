// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <QString>
#include <QVariant>

namespace Mattermost {

enum class SoundEvent {
    Native, Message, Favorite, Mention, PersonalMention, KTalk, IncomingCall, Sent, Missed, Declined
};

// Called only after the existing notification policy admits a post. The
// server-confirmed mention flag is mandatory even for an exact username.
inline SoundEvent postSoundEvent(bool ktalk, bool mentioned, bool personal, bool favorite)
{
    if (ktalk) return SoundEvent::KTalk;
    if (mentioned) return personal ? SoundEvent::PersonalMention : SoundEvent::Mention;
    return favorite ? SoundEvent::Favorite : SoundEvent::Message;
}

inline QString soundEventName(SoundEvent event)
{
    switch (event) {
    case SoundEvent::Message: return QStringLiteral("message");
    case SoundEvent::Favorite: return QStringLiteral("favorite");
    case SoundEvent::Mention: return QStringLiteral("mention");
    case SoundEvent::PersonalMention: return QStringLiteral("personalMention");
    case SoundEvent::KTalk: return QStringLiteral("ktalk");
    case SoundEvent::IncomingCall: return QStringLiteral("incomingCall");
    case SoundEvent::Sent: return QStringLiteral("sent");
    case SoundEvent::Missed: return QStringLiteral("missed");
    case SoundEvent::Declined: return QStringLiteral("declined");
    default: return {};
    }
}

inline QString soundModeKey(SoundEvent event)
{
    return QStringLiteral("sounds/") + soundEventName(event) + QStringLiteral("/mode");
}
inline QString soundFileKey(SoundEvent event)
{
    return QStringLiteral("sounds/") + soundEventName(event) + QStringLiteral("/file");
}
inline QString defaultSoundMode(SoundEvent event)
{
    if (event == SoundEvent::PersonalMention) return QStringLiteral("inherit");
    if (event == SoundEvent::Sent || event == SoundEvent::Missed) return QStringLiteral("off");
    return QStringLiteral("theme");
}

struct SoundChoice {
    enum Kind { System, Silent, File };
    Kind kind = System;
    QString source;
    int volume = 45;
};

// The reader is supplied by either the persisted options or the staged
// settings transaction. Both preview and delivery resolve the same choice.
template<class Read>
SoundChoice resolveSound(SoundEvent event, const Read& read, bool allowed = true)
{
    const int volume = std::clamp(read(QStringLiteral("sounds/volume"), QVariant(45)).toInt(), 0, 100);
    if (!allowed || volume == 0)
        return {SoundChoice::Silent, {}, volume};
    if (event == SoundEvent::Native)
        return {SoundChoice::System, {}, volume};
    const QString mode = read(soundModeKey(event), QVariant(defaultSoundMode(event))).toString();
    if (mode == QLatin1String("off"))
        return {SoundChoice::Silent, {}, volume};
    if (mode == QLatin1String("custom")) {
        const QString file = read(soundFileKey(event), QVariant(QString())).toString();
        return file.isEmpty() ? SoundChoice{SoundChoice::Silent, {}, volume}
                              : SoundChoice{SoundChoice::File, file, volume};
    }
    if (event == SoundEvent::PersonalMention && mode == QLatin1String("inherit"))
        return resolveSound(SoundEvent::Mention, read, allowed);

    const QString theme = read(QStringLiteral("sounds/theme"), QVariant(QStringLiteral("quiet"))).toString();
    if (theme == QLatin1String("silent"))
        return {SoundChoice::Silent, {}, volume};
    if (event == SoundEvent::IncomingCall && theme == QLatin1String("system"))
        return {SoundChoice::File, QStringLiteral(":/sounds/incoming-call.wav"), volume};
    // There is no native system event for local decline/send/missed sounds.
    if (theme == QLatin1String("system") && event != SoundEvent::Declined
        && event != SoundEvent::Sent && event != SoundEvent::Missed)
        return {SoundChoice::System, {}, volume};
    const auto prefix = theme == QLatin1String("minimal")
        ? QStringLiteral("builtin:minimal:") : QStringLiteral("builtin:");
    return {SoundChoice::File, prefix + soundEventName(event), volume};
}

} // namespace Mattermost
