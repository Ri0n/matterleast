// SPDX-License-Identifier: MIT
#pragma once

#include <QByteArray>
#include <QFile>

namespace AnimatedEmojiFixture {

// Two distinct 16x16 frames, 300 ms each, looping. Synthetic image data.
inline bool write(const QString& path, bool transparent = false)
{
    const auto bytes = QByteArray::fromBase64(transparent
        ? "R0lGODlhEAAQAIEAAAAAAP8AAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQJHgAAACwAAAAAEAAQAAAIMgABCBxIsKDBgwQDKFzI0CDDhwEcQlwocWLEghYVVpy4EWLHhx8bYsyIsKTJkyhTHgwIACH5BAkeAAAALAYABQAKAAoAgQAAAABk3AAAAAAAAAgSAAMIHEiwoMGDCBMqXMiwYcKAADs="
        : "R0lGODlhEAAQAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQAHgAAACwAAAAAEAAQAAAIHQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFgQEBACH5BAEeAAEALAAAAAAQABAAgQCAAAAAAAAAAAAAAAgdAAEIHEiwoMGDCBMqXMiwocOHECNKnEixosWBAQEAOw==");
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

} // namespace AnimatedEmojiFixture
