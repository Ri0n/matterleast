/**
 * @file BackendFile.cpp
 * @brief
 * @author Lyubomir Filipov
 * @date Jan 2, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include <QVariant>
#include "BackendFile.h"

namespace Mattermost {

BackendFile::BackendFile (const QJsonObject& jsonObject)
{
	id = jsonObject.value ("id").toString();
	name = jsonObject.value ("name").toString();
	mimeType = jsonObject.value ("mime_type").toString();
	size = jsonObject.value ("size").toVariant().toULongLong ();
	extension = jsonObject.value ("extension").toString();
    imageSize = QSize(jsonObject.value("width").toInt(), jsonObject.value("height").toInt());
}

BackendFile::~BackendFile () = default;

BackendFile::MediaKind BackendFile::mediaKind() const
{
    if (mimeType.startsWith(QLatin1String("audio/"), Qt::CaseInsensitive)) {
        return MediaKind::Audio;
    }
    if (mimeType.startsWith(QLatin1String("video/"), Qt::CaseInsensitive)) {
        return MediaKind::Video;
    }
    // A specific MIME type is authoritative. Fall back only for missing
    // or generic file types, not e.g. an image named something.mp3.
    if (!mimeType.isEmpty() && mimeType != QLatin1String("application/octet-stream"))
        return MediaKind::None;
    const QString lowerName = name.toLower();
    for (const auto* extension : {".mp4", ".mov", ".m4v", ".mkv", ".webm", ".avi"}) {
        if (lowerName.endsWith(QLatin1String(extension))) return MediaKind::Video;
    }
    for (const auto* extension : {".mp3", ".m4a", ".wav", ".flac",
                                  ".ogg", ".oga", ".opus", ".aac"}) {
        if (lowerName.endsWith(QLatin1String(extension))) return MediaKind::Audio;
    }
    return MediaKind::None;
}

} /* namespace Mattermost */
