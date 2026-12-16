// SPDX-License-Identifier: MIT
#pragma once
#include "Settings.h"
#include "options/MLOptions.h"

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
// retained separately from its static raster; active presentation subscribes to Qite.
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
                     Present present, Hit hit = {}, bool customStatus = false)
    {
        clear(target);
        if (source.isEmpty() || size.isEmpty())
            return;
        auto* binding = new HoverEmoji(target, source, size,
                                       std::move(present), std::move(hit), customStatus);
        binding->hovered_ = target->underMouse();
        binding->refreshPointerPosition();
        binding->synchronize();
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
        }, true);
    }

private:
    HoverEmoji(QWidget* target, const QString& source, const QSize& size,
               Present present, Hit hit, bool customStatus)
        : QObject(target), target_(target), source_(source), size_(size),
          present_(std::move(present)), hit_(std::move(hit)), customStatus_(customStatus)
    {
        setObjectName(QStringLiteral("_mlHoverEmoji"));
        target_->installEventFilter(this);
        target_->setMouseTracking(true);
        connect(MLOptions::instance()->optionObject<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT),
            &MLOptionObject::changed, this, [this] { synchronize(); });
    }

    QRect hitRect() const { return hit_ ? hit_() : target_->contentsRect(); }

    void stop()
    {
        const bool active = playback_.active();
        playback_.stop();
        if (active)
            present_(QPixmap());
    }

    void refreshPointerPosition()
    {
        if (hovered_)
            hoverPosition_ = target_->mapFromGlobal(QCursor::pos());
    }

    bool shouldPlay() const
    {
        if (!target_->isVisible())
            return false;
        const int mode = MLOptions::instance()->value<int>(EMOJI_ANIMATION_MODE, EMOJI_ANIMATION_MODE_DEFAULT);
        const bool autoplay = mode >= (customStatus_ ? 2 : 1);
        if (!autoplay && !hovered_)
            return false;
        const auto visible = target_->visibleRegion();
        const auto hit = hitRect();
        return (autoplay && visible.intersects(hit))
            || (hovered_ && hit.contains(hoverPosition_) && visible.contains(hoverPosition_));
    }

    void synchronize()
    {
        if (!shouldPlay()) {
            stop();
            return;
        }
        const bool wasActive = playback_.active();
        playback_.start(source_, size_, this, [this] {
            // Use the pointer-event position instead of polling the global
            // cursor: delivered positions also work on platforms without a
            // reliable global cursor, and clipping is checked independently.
            if (!shouldPlay()) {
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
        case QEvent::Show:
        case QEvent::WindowActivate:
            hovered_ = target_->underMouse();
            refreshPointerPosition();
            synchronize();
            break;
        case QEvent::Enter:
            hovered_ = true;
            refreshPointerPosition();
            synchronize();
            break;
        case QEvent::Move:
        case QEvent::Resize:
            refreshPointerPosition();
            synchronize();
            break;
        case QEvent::Paint:
            // A scroll can move a containing row without moving or showing
            // the label itself. Once the frame callback has unsubscribed a
            // clipped label, its next exposed paint is the restart trigger.
            // Active frames already check clipping in their callback.
            if (!playback_.active())
                synchronize();
            break;
        case QEvent::MouseMove: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            hovered_ = true;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            hoverPosition_ = mouse->position().toPoint();
#else
            hoverPosition_ = mouse->pos();
#endif
            synchronize();
            break;
        }
        case QEvent::Leave:
        case QEvent::WindowDeactivate:
            hovered_ = false;
            synchronize();
            break;
        case QEvent::Hide:
            hovered_ = false;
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
    bool customStatus_ = false;
    bool hovered_ = false;
    QPoint hoverPosition_;
    HoverEmojiPlayback playback_;
};

} // namespace Mattermost
