#pragma once

#include <QByteArray>
#include <QPixmap>
#include <QPixmapCache>

#include "backend/types/AvatarData.h"

namespace Mattermost {

inline QPixmap decodeAvatarImage(const QByteArray& data)
{
    QPixmap pixmap;
    pixmap.loadFromData(data);
    return pixmap;
}

// Content identity, rather than a user ID or address, prevents collisions
// between account domains and revisions. Qt bounds this GUI-thread cache;
// a decoded hit needs no encoded payload. When both caches miss the owning
// AvatarService reacquires the current revision on explicit graphical demand.
inline QPixmap avatarPixmap(const AvatarData& avatar)
{
    if (avatar.isNull())
        return {};

    const QString key = QStringLiteral("matterleast-avatar:") + avatar.contentDigest();
    QPixmap pixmap;
    if (QPixmapCache::find(key, &pixmap))
        return pixmap;

    if (!avatar.hasEncodedBytes())
        return {};
    pixmap = decodeAvatarImage(avatar.bytes());
    if (!pixmap.isNull())
        QPixmapCache::insert(key, pixmap);
    return pixmap;
}

} // namespace Mattermost
