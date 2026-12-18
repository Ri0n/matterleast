// SPDX-License-Identifier: MIT
#include "SoundThemeAudio.h"
#include "SoundThemeFiles.h"
#include "options/MLOptions.h"

#include <QCoreApplication>
#include <QPointer>
#include <QUrl>
#include <QDebug>

#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#endif

#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
#include <QSoundEffect>
#endif

namespace Mattermost {
namespace {
bool blocked = false;
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
QPointer<QSoundEffect> player;
bool pending = false;
bool previewing = false;
void stopLocalSound()
{
    pending = false;
    previewing = false;
    if (player) player->stop();
}
#endif
QString message(const char* text)
{
    return QCoreApplication::translate("SoundThemeAudio", text);
}
}

SoundChoice persistedSound(SoundEvent event, bool allowed)
{
    return resolveSound(event, [](const QString& key, const QVariant& fallback) {
        return MLOptions::instance()->value(key, fallback);
    }, allowed);
}

bool soundPreviewAvailable()
{
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    return true;
#else
    return false;
#endif
}

void stopSoundPreview()
{
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    if (previewing) stopLocalSound();
#endif
}

void blockSoundPreview(bool value)
{
    blocked = value;
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    if (blocked) stopLocalSound();
#endif
}

bool systemSoundInhibited()
{
#ifdef MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS
    auto request = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"), QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("Get"));
    request << QStringLiteral("org.freedesktop.Notifications") << QStringLiteral("Inhibited");
    const QDBusReply<QDBusVariant> reply = QDBusConnection::sessionBus().call(request, QDBus::Block, 150);
    return reply.isValid() && reply.value().variant().toBool();
#else
    return false;
#endif
}

namespace {
QString startLocalSound(const SoundChoice& choice, bool preview)
{
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    stopLocalSound();
#endif
    if (blocked)
        return message(QT_TRANSLATE_NOOP("SoundThemeAudio", "Preview is unavailable during an incoming call."));
    if (choice.kind == SoundChoice::Silent)
        return {};
    if (choice.kind == SoundChoice::System)
        return message(QT_TRANSLATE_NOOP("SoundThemeAudio", "The system selects this sound; use the system settings to preview it."));
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    const auto file = soundFileForChoice(choice);
    if (file.isEmpty())
        return message(QT_TRANSLATE_NOOP("SoundThemeAudio", "Choose a valid 16-bit PCM WAV file (mono or stereo, at most 30 seconds and 8 MB)."));
    if (!player) {
        player = new QSoundEffect(QCoreApplication::instance());
        QObject::connect(player.data(), &QSoundEffect::statusChanged, player.data(), [] {
            if (!pending || !player) return;
            if (player->status() == QSoundEffect::Ready) {
                pending = false;
                if (previewing || !systemSoundInhibited()) player->play();
            } else if (player->status() == QSoundEffect::Error) {
                pending = false;
                previewing = false;
                qWarning() << "Local sound could not load or open audio";
            }
        });
        QObject::connect(player.data(), &QSoundEffect::playingChanged, player.data(), [] {
            if (!pending && player && !player->isPlaying()) previewing = false;
        });
    }
    player->setVolume(static_cast<float>(choice.volume) / 100.0f);
    const auto source = QUrl::fromLocalFile(file);
    previewing = preview;
    pending = true;
    if (player->source() != source || player->status() == QSoundEffect::Error) {
        if (player->source() == source) player->setSource(QUrl());
        player->setSource(source);
    }
    if (pending && player->status() == QSoundEffect::Ready) {
        pending = false;
        if (previewing || !systemSoundInhibited()) player->play();
    } else if (player->status() == QSoundEffect::Error) {
        pending = false;
        previewing = false;
        return message(QT_TRANSLATE_NOOP("SoundThemeAudio", "The audio device or sound file is unavailable."));
    }
    return {};
#else
    Q_UNUSED(preview);
    return message(QT_TRANSLATE_NOOP("SoundThemeAudio", "This build has no local audio preview support."));
#endif
}

} // namespace

QString previewSound(const SoundChoice& choice)
{
    return startLocalSound(choice, true);
}

void playLocalSound(SoundEvent event)
{
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    if (blocked || previewing) return;
    const auto choice = persistedSound(event);
    if (choice.kind != SoundChoice::File || systemSoundInhibited()) return;
    const auto error = startLocalSound(choice, false);
    if (!error.isEmpty()) qWarning() << "Local event sound unavailable";
#else
    Q_UNUSED(event);
#endif
}

} // namespace Mattermost
