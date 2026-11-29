#pragma once

#include <QBuffer>
#include <QColor>
#include <QImage>

#include "backend/types/AvatarData.h"

inline Mattermost::AvatarData makeAvatarTestData(const QColor& color, int size)
{
    QImage image(size, size, QImage::Format_ARGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
        return {};
    return Mattermost::AvatarData(std::move(bytes));
}
