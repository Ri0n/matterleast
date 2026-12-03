#include "NotificationManager.h"

#include <QApplication>
#include <QTimer>
#include <QUrl>

#include "build-config.h"
#if BUILD_MULTIMEDIA
#include <QSoundEffect>
#endif

namespace Mattermost {

void NotificationManager::setRinging(bool ringing)
{
    if (!ringing) {
        if (ringtoneTimer_) ringtoneTimer_->stop();
#if BUILD_MULTIMEDIA
        if (ringtone_) ringtone_->stop();
#endif
        return;
    }
    if (ringtoneTimer_ && ringtoneTimer_->isActive()) return;
    const auto play = [this] {
#if BUILD_MULTIMEDIA
        if (!ringtone_) {
            ringtone_ = new QSoundEffect(this);
            ringtone_->setVolume(0.45f);
            ringtone_->setSource(QUrl(QStringLiteral("qrc:/sounds/incoming-call.wav")));
        }
        if (ringtone_->status() != QSoundEffect::Error) {
            ringtone_->play();
            return;
        }
#endif
        QApplication::beep();
    };
    if (!ringtoneTimer_) {
        ringtoneTimer_ = new QTimer(this);
        ringtoneTimer_->setInterval(2600);
        connect(ringtoneTimer_, &QTimer::timeout, this, play);
    }
    play();
    ringtoneTimer_->start();
}

} // namespace Mattermost
