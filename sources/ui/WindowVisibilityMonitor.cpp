// SPDX-License-Identifier: MIT
#include "WindowVisibilityMonitor.h"

#include <QEvent>
#include <QTimer>
#include <QWidget>

namespace Mattermost {

WindowVisibilityMonitor& WindowVisibilityMonitor::forWindow(QWidget& widget)
{
    auto* window = widget.window();
    if (auto* monitor = window->findChild<WindowVisibilityMonitor*>(
            QString(), Qt::FindDirectChildrenOnly))
        return *monitor;
    return *new WindowVisibilityMonitor(*window);
}

WindowVisibilityMonitor::WindowVisibilityMonitor(QWidget& window)
    : QObject(&window), window_(window)
{
    window_.installEventFilter(this);
    refresh();
}

QMetaObject::Connection WindowVisibilityMonitor::observe(QObject* context, Observer observer)
{
    if (!context || !observer)
        return {};
    const auto connection = connect(this, &WindowVisibilityMonitor::visibilityChanged,
                                    context, observer, Qt::DirectConnection);
    observer(visibility_);
    return connection;
}

bool WindowVisibilityMonitor::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == &window_ || watched == handle_.data()) {
        switch (event->type()) {
        case QEvent::Expose:
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::WindowStateChange:
        case QEvent::WinIdChange:
        case QEvent::PlatformSurface:
            // Inspect after Qt has processed the transition, including a
            // replacement native window handle. Coalesce bursts of events.
            scheduleRefresh();
            break;
        default:
            break;
        }
    }
    return false;
}

void WindowVisibilityMonitor::scheduleRefresh()
{
    if (refreshPending_)
        return;
    refreshPending_ = true;
    QTimer::singleShot(0, this, [this] {
        refreshPending_ = false;
        refresh();
    });
}

void WindowVisibilityMonitor::refresh()
{
    auto* handle = window_.windowHandle();
    if (handle_ != handle) {
        if (handle_)
            handle_->removeEventFilter(this);
        handle_ = handle;
        if (handle_)
            handle_->installEventFilter(this);
    }

    auto next = Visibility::Unknown;
    if (!window_.isVisible() || window_.isMinimized())
        next = Visibility::Hidden;
    else if (handle_)
        next = handle_->isExposed() ? Visibility::Visible : Visibility::Occluded;

    if (next != visibility_) {
        visibility_ = next;
        emit visibilityChanged(next);
    }
}

} // namespace Mattermost
