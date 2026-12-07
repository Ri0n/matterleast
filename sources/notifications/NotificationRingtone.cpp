#include "NotificationManager.h"

#include <QApplication>
#include <QDebug>
#include <QFile>
#include <QTimer>
#include <QUrl>

#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
#include <QSoundEffect>
#endif

namespace Mattermost {

void NotificationManager::setRinging(bool ringing)
{
    if (!ringing) {
        if (ringtoneTimer_) ringtoneTimer_->stop();
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
        if (ringtone_) ringtone_->stop();
#endif
        return;
    }
    if (ringtoneTimer_ && ringtoneTimer_->isActive()) return;

    if (!ringtoneTimer_) {
        ringtoneTimer_ = new QTimer(this);
        ringtoneTimer_->setInterval(2600);
        connect(ringtoneTimer_, &QTimer::timeout, this, [this] {
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
            if (ringtone_->status() == QSoundEffect::Ready) {
                if (!ringtone_->isPlaying()) ringtone_->play();
            }
            // Loading is asynchronous. Do not repeatedly substitute a
            // system beep for an unavailable audio device or invalid WAV.
#else
            QApplication::beep();
#endif
        });
    }

    ringtoneTimer_->start();
#ifdef MATTERLEAST_RINGTONE_MULTIMEDIA
    if (!ringtone_) {
        ringtone_ = new QSoundEffect(this);
        ringtone_->setVolume(0.45f);
        connect(ringtone_, &QSoundEffect::statusChanged, this, [this] {
            qDebug() << "MatterLeast ringtone status:" << ringtone_->status();
            if (ringtone_->status() == QSoundEffect::Ready && ringtoneTimer_->isActive()) {
                ringtone_->play();
            } else if (ringtone_->status() == QSoundEffect::Error) {
                qWarning() << "MatterLeast ringtone could not load or open audio:"
                           << ringtone_->source();
                if (ringtoneTimer_->isActive()) QApplication::beep();
            }
        });
        connect(ringtone_, &QSoundEffect::playingChanged, this, [this] {
            qDebug() << "MatterLeast ringtone playing:" << ringtone_->isPlaying();
        });
        qInfo() << "MatterLeast ringtone: Qt Multimedia, WAV present:"
                << QFile::exists(QStringLiteral(":/sounds/incoming-call.wav"));
        ringtone_->setSource(QUrl(QStringLiteral("qrc:/sounds/incoming-call.wav")));
    } else if (ringtone_->status() == QSoundEffect::Ready) {
        ringtone_->play();
    } else if (ringtone_->status() == QSoundEffect::Error) {
        // Retry the audio device/resource for a later invitation.
        ringtone_->setSource(QUrl());
        ringtone_->setSource(QUrl(QStringLiteral("qrc:/sounds/incoming-call.wav")));
    }
#else
    qInfo() << "MatterLeast ringtone: system beep (Qt Multimedia not built)";
    QApplication::beep();
#endif
}

} // namespace Mattermost
