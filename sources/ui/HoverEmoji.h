// SPDX-License-Identifier: MIT
#pragma once

#include <QCursor>
#include <QEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QRegion>
#include <QStyle>
#include <functional>
#include <utility>

#include "ui/EmojiRaster.h"
#include "qiteanimation.h"

namespace Mattermost {

// No decoder or timer belongs to a widget or row. The original source is
// retained separately from its static raster; only hover subscribes to Qite.
class HoverEmojiPlayback
{
public:
    ~HoverEmojiPlayback() { stop(); }
    HoverEmojiPlayback() = default;
    HoverEmojiPlayback(const HoverEmojiPlayback&) = delete;
    HoverEmojiPlayback& operator=(const HoverEmojiPlayback&) = delete;

    void start(const QString& source, const QSize& size, QObject* owner,
               std::function<void()> changed)
    {
        if (source_ == source && size_ == size)
            return;
        stop();
        source_ = source;
        size_ = size;
        const auto format = EmojiRaster::animationFormat(source);
        if (format.isEmpty())
            return;
        scheduler_ = &ITEAnimationScheduler::instance();
        subscription_ = scheduler_->subscribe(EmojiRaster::sourcePath(source), format,
                                                size, owner, std::move(changed));
    }

    bool active() const { return scheduler_ && subscription_; }
    QPixmap frame() const
    {
        return active() ? scheduler_->pixmap(subscription_) : QPixmap();
    }

    void stop()
    {
        if (active())
            scheduler_->unsubscribe(subscription_);
        subscription_ = 0;
        source_.clear();
        size_ = QSize();
    }

    static QPixmap centered(const QPixmap& frame, const QSize& size)
    {
        if (frame.isNull() || size.isEmpty())
            return {};
        if (frame.size() == size)
            return frame;
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto scaled = frame.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        painter.drawPixmap((size.width() - scaled.width()) / 2,
                           (size.height() - scaled.height()) / 2, scaled);
        return result;
    }

private:
    QPointer<ITEAnimationScheduler> scheduler_;
    ITEAnimationScheduler::Subscription subscription_ = 0;
    QString source_;
    QSize size_;
};

// Widgets with different presentation (label, icon, clickable status row)
// share the same hover lifecycle. An empty frame means restore the still.
class HoverEmoji final : public QObject
{
public:
    using Present = std::function<void(const QPixmap&)>;
    using Hit = std::function<QRect()>;

    static void clear(QWidget* target)
    {
        delete target->findChild<QObject*>(QStringLiteral("_mlHoverEmoji"),
                                           Qt::FindDirectChildrenOnly);
    }

    static void bind(QWidget* target, const QString& source, const QSize& size,
                     Present present, Hit hit = {})
    {
        clear(target);
        if (source.isEmpty() || size.isEmpty())
            return;
        auto* binding = new HoverEmoji(target, source, size,
                                       std::move(present), std::move(hit));
        if (target->underMouse())
            binding->synchronize(target->mapFromGlobal(QCursor::pos()));
    }

    static void setLabel(QLabel* label, const QPixmap& still, const QString& source)
    {
        label->setPixmap(still);
        bind(label, source, still.size(), [label, still](const QPixmap& frame) {
            label->setPixmap(frame.isNull() ? still :
                HoverEmojiPlayback::centered(frame, still.size()));
        }, [label, size = still.size()] {
            return QStyle::alignedRect(label->layoutDirection(), label->alignment(),
                                       size, label->contentsRect());
        });
    }

private:
    HoverEmoji(QWidget* target, const QString& source, const QSize& size,
               Present present, Hit hit)
        : QObject(target), target_(target), source_(source), size_(size),
          present_(std::move(present)), hit_(std::move(hit))
    {
        setObjectName(QStringLiteral("_mlHoverEmoji"));
        target_->installEventFilter(this);
        target_->setMouseTracking(true);
    }

    QRect hitRect() const { return hit_ ? hit_() : target_->contentsRect(); }

    void stop()
    {
        const bool active = playback_.active();
        playback_.stop();
        if (active)
            present_(QPixmap());
    }

    void synchronize(const QPoint& pos)
    {
        if (!target_->isVisible() || !hitRect().contains(pos)
            || !target_->visibleRegion().contains(pos)) {
            stop();
            return;
        }
        const bool wasActive = playback_.active();
        playback_.start(source_, size_, this, [this] {
            // A scroll area may clip its children without hiding them.
            const auto pos = target_->mapFromGlobal(QCursor::pos());
            if (!target_->isVisible() || !hitRect().contains(pos)
                || !target_->visibleRegion().contains(pos)) {
                stop();
                return;
            }
            present_(playback_.frame());
        });
        if (!wasActive && playback_.active())
            present_(playback_.frame());
    }

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched != target_)
            return false;
        switch (event->type()) {
        case QEvent::Enter:
        case QEvent::Move:
        case QEvent::Resize:
            if (target_->underMouse())
                synchronize(target_->mapFromGlobal(QCursor::pos()));
            break;
        case QEvent::MouseMove: {
            auto* mouse = static_cast<QMouseEvent*>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            synchronize(mouse->position().toPoint());
#else
            synchronize(mouse->pos());
#endif
            break;
        }
        case QEvent::Leave:
        case QEvent::Hide:
        case QEvent::WindowDeactivate:
            stop();
            break;
        default:
            break;
        }
        return false;
    }

    QWidget* target_;
    QString source_;
    QSize size_;
    Present present_;
    Hit hit_;
    HoverEmojiPlayback playback_;
};

} // namespace Mattermost
