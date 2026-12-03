#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

namespace Mattermost {

struct NotificationTarget {
    QString channelId;
    QString postId;
    QString rootId;
    QString callId = {};
    // The exact originating connection; QPointer invalidates delayed clicks
    // when that session disappears, even if its remote IDs are reused.
    QPointer<QObject> accountSession;

    bool isValid() const
    {
        return accountSession && !channelId.isEmpty() && !postId.isEmpty();
    }
};

} // namespace Mattermost
