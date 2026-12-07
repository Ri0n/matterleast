// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QtQml/qqmlregistration.h>

namespace Mattermost {
// Only presentation of the latest frame, no media or participant ownership.
class MobileCallVideo : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QImage frame READ frame WRITE setFrame NOTIFY frameChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
public:
    explicit MobileCallVideo(QQuickItem* parent = nullptr) : QQuickItem(parent)
    {
        setFlag(ItemHasContents);
    }
    QImage frame() const { return frame_; }
    bool ready() const { return !frame_.isNull(); }
    void setFrame(const QImage& value)
    {
        if (frame_.cacheKey() == value.cacheKey()) return;
        const bool wasReady = ready();
        frame_ = value;
        update();
        emit frameChanged();
        if (wasReady != ready()) emit readyChanged();
    }
signals:
    void frameChanged();
    void readyChanged();
protected:
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override
    {
        QQuickItem::geometryChange(newGeometry, oldGeometry);
        if (newGeometry.size() != oldGeometry.size()) update();
    }
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override
    {
        auto* node = static_cast<QSGImageNode*>(oldNode);
        if (!ready()) {
            delete node;
            return nullptr;
        }
        // Qt blocks the GUI thread during synchronization. Keep the old
        // texture until the new one exists; no intermediate cleared raster.
        if (!node || uploadedKey_ != frame_.cacheKey()) {
            auto* texture = window()->createTextureFromImage(frame_);
            if (texture) {
                if (!node) {
                    node = window()->createImageNode();
                    if (!node) {
                        delete texture;
                        return nullptr;
                    }
                    node->setOwnsTexture(true);
                    node->setFiltering(QSGTexture::Linear);
                }
                node->setTexture(texture);
                uploadedKey_ = frame_.cacheKey();
            }
        }
        if (node) {
            const auto size = QSizeF(node->texture()->textureSize())
                .scaled(boundingRect().size(), Qt::KeepAspectRatio);
            node->setRect(QRectF((width() - size.width()) / 2, (height() - size.height()) / 2,
                                 size.width(), size.height()));
        }
        return node;
    }
private:
    QImage frame_;
    qint64 uploadedKey_ = 0; // Accessed only during scene graph synchronization.
};
}
