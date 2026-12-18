#include "NotificationManager.h"
#include "SoundThemeAudio.h"
#include "SoundThemeFiles.h"

#include <QApplication>
#include <QDebug>
#include <QTimer>
#include <QUrl>

#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
#include <QSoundEffect>
#endif

namespace Mattermost {

void NotificationManager::setRinging(bool ringing)
{
    blockSoundPreview(ringing);
    if (!ringing) {
        if (ringtoneTimer_) ringtoneTimer_->stop();
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
        if (ringtone_) ringtone_->stop();
#endif
        return;
    }
    if (ringtoneTimer_ && ringtoneTimer_->isActive()) return;
    const auto choice = persistedSound(SoundEvent::IncomingCall);
    if (choice.kind == SoundChoice::Silent) return;
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    const QString file = soundFileForChoice(choice);
    if (file.isEmpty()) {
        qWarning() << "Invalid incoming call sound";
        return;
    }
#else
    // Preserve the original optional-multimedia build's ringtone fallback.
    // A custom WAV cannot be played in that build; never beep in its place.
    if (choice.source != QLatin1String(":/sounds/incoming-call.wav")
        && !choice.source.startsWith(QLatin1String("builtin:"))) return;
#endif
    if (!ringtoneTimer_) {
        ringtoneTimer_ = new QTimer(this);
        ringtoneTimer_->setInterval(2600);
        connect(ringtoneTimer_, &QTimer::timeout, this, [this] {
            if (systemSoundInhibited()) {
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
                if (ringtone_) ringtone_->stop();
#endif
                return;
            }
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
            if (ringtone_ && ringtone_->status() == QSoundEffect::Ready && !ringtone_->isPlaying())
                ringtone_->play();
#else
            QApplication::beep();
#endif
        });
    }
    ringtoneTimer_->start();
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    if (!ringtone_) {
        ringtone_ = new QSoundEffect(this);
        connect(ringtone_, &QSoundEffect::statusChanged, this, [this] {
            if (ringtone_->status() == QSoundEffect::Ready && ringtoneTimer_->isActive()
                && !systemSoundInhibited())
                ringtone_->play();
            else if (ringtone_->status() == QSoundEffect::Error)
                qWarning() << "MatterLeast ringtone could not load or open audio";
        });
    }
    ringtone_->setVolume(static_cast<float>(choice.volume) / 100.0f);
    const auto url = QUrl::fromLocalFile(file);
    if (ringtone_->source() != url || ringtone_->status() == QSoundEffect::Error) {
        if (ringtone_->source() == url) ringtone_->setSource(QUrl());
        ringtone_->setSource(url);
    }
    if (ringtone_->status() == QSoundEffect::Ready && !ringtone_->isPlaying()
        && !systemSoundInhibited())
        ringtone_->play();
#else
    if (!systemSoundInhibited()) QApplication::beep();
#endif
}

} // namespace Mattermost
