// SPDX-License-Identifier: MIT
#include "MobileAnimatedEmoji.h"
#include "ui/EmojiRaster.h"
#include <QPainter>
#include <QQuickWindow>
#include <QtMath>

namespace Mattermost {

MobileAnimatedEmoji::MobileAnimatedEmoji(QQuickItem* parent) : QQuickPaintedItem(parent)
{
    connect(this, &QQuickItem::windowChanged, this, [this] { synchronize(); });
}

MobileAnimatedEmoji::~MobileAnimatedEmoji()
{
    if (scheduler_ && subscription_)
        scheduler_->unsubscribe(subscription_);
}

void MobileAnimatedEmoji::setSource(const QUrl& source)
{
    if (source_ == source)
        return;
    release();
    source_ = source;
    emit sourceChanged();
    synchronize();
}

void MobileAnimatedEmoji::setActive(bool active)
{
    if (active_ == active)
        return;
    active_ = active;
    emit activeChanged();
    synchronize();
}

void MobileAnimatedEmoji::componentComplete()
{
    QQuickPaintedItem::componentComplete();
    synchronize();
}

void MobileAnimatedEmoji::geometryChange(const QRectF& geometry, const QRectF& oldGeometry)
{
    QQuickPaintedItem::geometryChange(geometry, oldGeometry);
    if (geometry.size() != oldGeometry.size())
        synchronize();
}

void MobileAnimatedEmoji::release()
{
    if (scheduler_ && subscription_)
        scheduler_->unsubscribe(subscription_);
    subscription_ = 0;
    size_ = QSize();
    if (!frame_.isNull()) {
        frame_ = QImage();
        update();
        emit readyChanged();
    }
}

void MobileAnimatedEmoji::synchronize()
{
    if (!isComponentComplete() || !active_ || !window() || width() <= 0 || height() <= 0) {
        release();
        return;
    }
    const qreal dpr = window()->devicePixelRatio();
    const QSize size(qMax(1, qCeil(width() * dpr)), qMax(1, qCeil(height() * dpr)));
    if (subscription_ && size_ == size)
        return;
    release();
    const auto path = EmojiRaster::sourcePath(source_.toString());
    const auto format = EmojiRaster::animationFormat(path);
    if (format.isEmpty())
        return;
    scheduler_ = &ITEAnimationScheduler::instance();
    size_ = size;
    subscription_ = scheduler_->subscribe(path, format, size_, this, [this] { present(); });
    if (subscription_)
        present();
}

void MobileAnimatedEmoji::present()
{
    const bool wasReady = ready();
    frame_ = scheduler_ && subscription_ ? scheduler_->pixmap(subscription_).toImage() : QImage();
    update();
    if (wasReady != ready())
        emit readyChanged();
}

void MobileAnimatedEmoji::paint(QPainter* painter)
{
    if (frame_.isNull())
        return;
    const auto size = QSizeF(frame_.size()).scaled(boundingRect().size(), Qt::KeepAspectRatio);
    const QRectF target((width() - size.width()) / 2, (height() - size.height()) / 2,
                        size.width(), size.height());
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(target, frame_);
}

} // namespace Mattermost
