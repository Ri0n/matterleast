// SPDX-License-Identifier: MIT
#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <QEvent>
#include <QPointer>
#include <QTimer>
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

    void clear() { pending_.clear(); }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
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
            if (!owner_.isVisible() || !window || window->isMinimized())
                return;
            auto requests = std::exchange(pending_, {});
            for (auto& request : requests)
                request();
        });
    }

    QWidget& owner_;
    QPointer<QWidget> window_;
    std::vector<std::function<void()>> pending_;
    bool scheduled_ = false;
};

} // namespace Mattermost
