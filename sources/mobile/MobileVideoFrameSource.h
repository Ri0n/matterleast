// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QVideoFrame>
#include <QVideoSink>
#include <QtQml/qqmlregistration.h>

namespace Mattermost {
// Adapt the model's latest CPU image to Qt Multimedia without owning the sink.
class MobileVideoFrameSource : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QImage frame READ frame WRITE setFrame NOTIFY frameChanged)
    Q_PROPERTY(QVideoSink* sink READ sink WRITE setSink NOTIFY sinkChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
public:
    using QObject::QObject;
    QImage frame() const { return frame_; }
    QVideoSink* sink() const { return sink_.data(); }
    bool ready() const { return !frame_.isNull(); }

    void setSink(QVideoSink* value)
    {
        if (sink_ == value) return;
        sink_ = value;
        present();
        emit sinkChanged();
    }
    void setFrame(const QImage& value)
    {
        if (frame_.cacheKey() == value.cacheKey()) return;
        const bool wasReady = ready();
        frame_ = value;
        present();
        emit frameChanged();
        if (wasReady != ready()) emit readyChanged();
    }
signals:
    void frameChanged();
    void sinkChanged();
    void readyChanged();
private:
    void present()
    {
        if (sink_)
            sink_->setVideoFrame(ready() ? QVideoFrame(frame_) : QVideoFrame());
    }
    QImage frame_;
    QPointer<QVideoSink> sink_;
};
}
