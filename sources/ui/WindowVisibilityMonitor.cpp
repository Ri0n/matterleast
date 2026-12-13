// SPDX-License-Identifier: MIT
#include "WindowVisibilityMonitor.h"

#include <QEvent>
#include <QLoggingCategory>
#include <QGuiApplication>
#include <QTimer>
#include <QWidget>

namespace Mattermost {
namespace {
Q_LOGGING_CATEGORY(visibilityLog, "matterleast.window.visibility", QtWarningMsg)

const char* stateName(WindowVisibilityMonitor::Visibility state)
{
    using Visibility = WindowVisibilityMonitor::Visibility;
    switch (state) {
    case Visibility::Unknown: return "Unknown";
    case Visibility::Visible: return "Visible";
    case Visibility::Hidden: return "Hidden";
    case Visibility::Occluded: return "Occluded";
    }
    return "Unknown";
}
} // namespace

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

QMetaObject::Connection WindowVisibilityMonitor::observeFrames(QObject* context, std::function<void()> observer)
{
    if (!QGuiApplication::platformName().startsWith(QLatin1String("wayland"))
        || !context || !observer)
        return {};
    return connect(this, &WindowVisibilityMonitor::frameReady,
                   context, observer, Qt::DirectConnection);
}

bool WindowVisibilityMonitor::requestFrame()
{
    if (!handle_ || !handle_->isExposed()
        || !QGuiApplication::platformName().startsWith(QLatin1String("wayland")))
        return false;
    if (!framePending_) {
        framePending_ = true;
        handle_->requestUpdate();
    }
    return true;
}

bool WindowVisibilityMonitor::eventFilter(QObject* watched, QEvent* event)
{
    // QWidgetWindow's default UpdateRequest handler repaints the *entire*
    // widget. Consume only a native request initiated by this service; the
    // subscribers invalidate their own dirty regions. Ordinary QWidget
    // UpdateRequest events still reach Qt's backing-store machinery.
    if (watched == handle_.data() && event->type() == QEvent::UpdateRequest && framePending_) {
        framePending_ = false;
        emit frameReady();
        return true;
    }
    if (watched == &window_ || watched == handle_.data()) {
        switch (event->type()) {
        case QEvent::Expose:
            // Some QPA backends deliver expose notifications during normal
            // drawing. Do not post another event for an unchanged exposure.
            if (handle_ && window_.isVisible() && !window_.isMinimized()) {
                const auto exposed = handle_->isExposed();
                const auto next = exposed ? Visibility::Visible : Visibility::Occluded;
                if (next != visibility_) scheduleRefresh();
            }
            break;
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
        framePending_ = false;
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
        qCDebug(visibilityLog) << QGuiApplication::platformName()
            << stateName(visibility_) << "->" << stateName(next)
            << "exposed:" << (handle_ && handle_->isExposed())
            << "minimized:" << window_.isMinimized();
        visibility_ = next;
        // A hidden surface can lose the outstanding native request. A new
        // exposed surface must be able to request another frame.
        if (next == Visibility::Hidden || next == Visibility::Occluded)
            framePending_ = false;
        emit visibilityChanged(next);
    }
}

} // namespace Mattermost
