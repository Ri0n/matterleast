// SPDX-License-Identifier: MIT
#pragma once
#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include "qiteanimation.h"

namespace Mattermost {

// GUI-thread subscriptions share the QITE decoder and current pixmap.
// The render thread consumes only an implicitly shared QImage snapshot.
class MobileAnimatedEmoji : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
public:
    explicit MobileAnimatedEmoji(QQuickItem* parent = nullptr);
    ~MobileAnimatedEmoji() override;
    QUrl source() const { return source_; }
    void setSource(const QUrl& source);
    bool active() const { return active_; }
    void setActive(bool active);
    bool ready() const { return !frame_.isNull(); }
    void paint(QPainter* painter) override;
signals:
    void sourceChanged();
    void activeChanged();
    void readyChanged();
protected:
    void componentComplete() override;
    void geometryChange(const QRectF& geometry, const QRectF& oldGeometry) override;
private:
    void synchronize();
    void release();
    void present();
    QUrl source_;
    QSize size_;
    QImage frame_;
    QPointer<ITEAnimationScheduler> scheduler_;
    ITEAnimationScheduler::Subscription subscription_ = 0;
    bool active_ = false;
};

} // namespace Mattermost
