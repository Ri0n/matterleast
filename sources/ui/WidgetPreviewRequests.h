// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <QEvent>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QWidget>

namespace Mattermost {

// Automatic preview demand belongs to a visible presentation, not to the
// account's transport. Keep pending work with its widget and retry on show;
// an already issued request can finish and populate the shared HTTP cache.
class WidgetPreviewRequests final : public QObject
{
public:
    explicit WidgetPreviewRequests(QWidget& owner)
        : QObject(&owner), owner_(owner)
    {
        owner_.installEventFilter(this);
    }

    void enqueue(std::function<void()> request)
    {
        pending_.push_back(std::move(request));
        schedule();
    }

    void clear()
    {
        pending_.clear();
        watch(nullptr, nullptr);
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::DynamicPropertyChange:
        case QEvent::Show:
        case QEvent::ParentChange:
        case QEvent::WindowStateChange:
            if (!pending_.empty()) schedule();
            break;
        default:
            break;
        }
        return false;
    }

private:
    void watch(QWidget* row, QWidget* viewport)
    {
        if (row_ == row && viewport_ == viewport) return;
        if (row_ && row_ != &owner_) row_->removeEventFilter(this);
        if (viewport_) viewport_->removeEventFilter(this);
        row_ = row;
        viewport_ = viewport;
        if (row && row != &owner_) row->installEventFilter(this);
        if (viewport) viewport->installEventFilter(this);
    }

    bool inDemandRange()
    {
        // A resident row is shown even when completely outside the clip.
        // Observe its moves only while there is a request waiting to start.
        for (auto* row = &owner_; row->parentWidget(); row = row->parentWidget()) {
            auto* viewport = row->parentWidget();
            const auto direction = viewport->property("longListScrollDirection");
            if (!direction.isValid()) continue;
            const int h = viewport->height();
            const int lead = direction.toInt() * h;
            if (h > 0 && row->geometry().bottom() >= qMin(0, lead)
                && row->y() < h + qMax(0, lead))
                break;
            watch(row, viewport);
            return false;
        }
        watch(nullptr, nullptr);
        return true;
    }

    void schedule()
    {
        if (scheduled_) return;
        scheduled_ = true;
        QTimer::singleShot(0, this, [this] {
            scheduled_ = false;
            auto* window = owner_.window();
            if (window != window_.data()) {
                if (window_ && window_.data() != &owner_)
                    window_->removeEventFilter(this);
                window_ = window;
                if (window_ && window_.data() != &owner_)
                    window_->installEventFilter(this);
            }
            // Qt can leave isVisible() true on a minimized top-level widget.
            if (pending_.empty() || !owner_.isVisible() || !window || window->isMinimized() || !inDemandRange())
                return;
            auto requests = std::exchange(pending_, {});
            for (auto& request : requests)
                request();
        });
    }

    QWidget& owner_;
    QPointer<QWidget> window_;
    QPointer<QWidget> row_;
    QPointer<QWidget> viewport_;
    std::vector<std::function<void()>> pending_;
    bool scheduled_ = false;
};

} // namespace Mattermost
