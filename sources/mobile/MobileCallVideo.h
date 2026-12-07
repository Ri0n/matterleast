// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QImage>
#include <QPainter>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>

namespace Mattermost {
// Only presentation of the latest frame, no media or participant ownership.
class MobileCallVideo : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QImage frame READ frame WRITE setFrame NOTIFY frameChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY frameChanged)
public:
    using QQuickPaintedItem::QQuickPaintedItem;
    QImage frame() const { return frame_; }
    bool ready() const { return !frame_.isNull(); }
    void setFrame(const QImage& value)
    {
        if (frame_.cacheKey() == value.cacheKey()) return;
        frame_ = value;
        update();
        emit frameChanged();
    }
    void paint(QPainter* painter) override
    {
        if (!ready()) return;
        const auto size = QSizeF(frame_.size()).scaled(boundingRect().size(), Qt::KeepAspectRatio);
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter->drawImage(QRectF((width() - size.width()) / 2, (height() - size.height()) / 2,
                                  size.width(), size.height()), frame_);
    }
signals:
    void frameChanged();
private:
    QImage frame_;
};
}
