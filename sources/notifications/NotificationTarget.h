#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include "SoundTheme.h"

namespace Mattermost {

struct NotificationTarget {
    QString channelId;
    QString postId;
    QString rootId;
    QString callId = {};
    // The exact originating connection; QPointer invalidates delayed clicks
    // when that session disappears, even if its remote IDs are reused.
    QPointer<QObject> accountSession;
    SoundEvent soundEvent = SoundEvent::Native;
    bool soundAllowed = true;

    bool isValid() const
    {
        return accountSession && !channelId.isEmpty() && !postId.isEmpty();
    }
};

} // namespace Mattermost
