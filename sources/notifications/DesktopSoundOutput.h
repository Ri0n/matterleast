// SPDX-License-Identifier: MIT
#pragma once

#include "SoundPolicy.h"
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>

class QSoundEffect;
namespace Mattermost {

// Desktop-only output, shared by previews, outgoing events and the repeated
// incoming ringtone. Native message notification sounds are delegated to the
// notification service, not played by this object.
class DesktopSoundOutput final : public QObject
{
public:
    static DesktopSoundOutput& instance();
    static QVariantMap savedSettings();
    static bool canPreview();
    QString nativeFile(const SoundChoice& choice);
    void playEvent(SoundEvent event);
    bool preview(SoundEvent event, const QVariantMap& draft);
    void stopPreview();
    void setRinging(bool ringing);

private:
    explicit DesktopSoundOutput(QObject* parent);
    enum class Mode { Idle, Event, Preview, Ring };
    bool start(const SoundChoice& choice, Mode mode);
    void stop();
    QTemporaryDir files_;
    QTimer repeat_;
    QSoundEffect* effect_ = nullptr;
    Mode mode_ = Mode::Idle;
    bool ringing_ = false;
    bool pending_ = false;
};

} // namespace Mattermost
