// SPDX-License-Identifier: MIT
#pragma once

#include <QCoreApplication>
#include <QImage>
#include <QRunnable>
#include <QThreadPool>
#include <utility>

namespace Mattermost::PreviewImage {

inline QSize fitImage(QSize size, QSize bounds)
{
    if (size.width() <= bounds.width() && size.height() <= bounds.height())
        return size;
    return size.scaled(bounds, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
}

inline QImage inlineRaster(QImage image, QSize bounds)
{
    if (image.isNull() || bounds.isEmpty())
        return image;
    const auto target = fitImage(image.size(), bounds);
    if (target != image.size()) {
        auto scaled = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (!scaled.isNull())
            return scaled;
    }
    return image;
}

template<typename Load, typename Callback>
void decodeAsync(Load load, QSize bounds, Callback callback)
{
    QThreadPool::globalInstance()->start(QRunnable::create(
        [load = std::move(load), bounds, callback = std::move(callback)]() mutable {
            auto image = load();
            const auto intrinsic = image.size();
            image = inlineRaster(std::move(image), bounds);
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app,
                    [callback = std::move(callback), image = std::move(image), intrinsic]() mutable {
                        callback(std::move(image), intrinsic);
                    }, Qt::QueuedConnection);
        }));
}

} // namespace Mattermost::PreviewImage
