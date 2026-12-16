#include "DesktopActivitySource.h"
#include "WaylandIdleSource.h"

#include <QCoreApplication>
#include <QDebug>
#include <QEvent>
#include <QGuiApplication>

#include "backend/UserActivityMonitor.h"

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#if defined(MATTERLEAST_HAVE_XSS)
#include <X11/Xlib.h>
#include <X11/extensions/scrnsaver.h>
// Xlib exposes KeyPress as a preprocessor macro, colliding with QEvent.
#ifdef KeyPress
#undef KeyPress
#endif
#endif

namespace Mattermost {

DesktopActivitySource& DesktopActivitySource::instance()
{
    static QPointer<DesktopActivitySource> source;
    if (!source)
        source = new DesktopActivitySource(QCoreApplication::instance());
    return *source;
}

DesktopActivitySource::DesktopActivitySource(QObject* parent)
    : QObject(parent)
{
    if (auto* application = QCoreApplication::instance())
        application->installEventFilter(this);
}

DesktopActivitySource::~DesktopActivitySource()
{
    if (auto* application = QCoreApplication::instance())
        application->removeEventFilter(this);
    setMonitor(nullptr);
}

void DesktopActivitySource::setMonitor(UserActivityMonitor* monitor)
{
    if (_monitor)
        _monitor->setIdleTimeProvider({});
    _monitor = monitor;
    if (!_monitor)
        return;
#ifdef Q_OS_LINUX
    const auto platform = QGuiApplication::platformName();
    const auto sessionType = qEnvironmentVariable("XDG_SESSION_TYPE");
    const bool wayland = platform.startsWith(QLatin1String("wayland"))
        || (platform == QLatin1String("xcb")
            && (sessionType.compare(QLatin1String("wayland"), Qt::CaseInsensitive) == 0
                || (sessionType.isEmpty() && !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))));
    qInfo().noquote() << "MatterLeast presence: Qt platform" << platform
                      << "session" << sessionType;
    if (wayland) {
        _monitor->setIdleTimeProvider(makeWaylandIdleProvider());
        return;
    }
#endif
    _monitor->setIdleTimeProvider([reportedNative = false, reportedFallback = false]() mutable {
        const auto idle = DesktopActivitySource::systemIdleTimeMs();
        if (idle >= 0 && !reportedNative) {
#ifdef Q_OS_WIN
            qInfo("MatterLeast presence: using GetLastInputInfo");
#elif defined(MATTERLEAST_HAVE_XSS)
            qInfo("MatterLeast presence: using XScreenSaver");
#endif
            reportedNative = true;
        } else if (idle < 0 && !reportedFallback) {
            qInfo("MatterLeast presence: global idle unavailable; using local Qt input only");
            reportedFallback = true;
        }
        return idle;
    });
}

bool DesktopActivitySource::eventFilter(QObject* watched, QEvent* event)
{
    if (event) {
        switch (event->type()) {
        case QEvent::MouseMove:
        case QEvent::HoverMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
            emit mouseActivity(watched, event);
            break;
        default:
            break;
        }
        if (!_monitor)
            return false;
        switch (event->type()) {
        case QEvent::KeyPress:
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::Wheel:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TabletPress:
            _monitor->recordInput();
            break;
        default:
            break;
        }
    }
    return false;
}

qint64 DesktopActivitySource::systemIdleTimeMs()
{
#ifdef Q_OS_WIN
    LASTINPUTINFO lastInput {};
    lastInput.cbSize = sizeof(lastInput);
    if (GetLastInputInfo(&lastInput)) {
        // GetLastInputInfo uses a 32-bit tick count; unsigned subtraction also
        // handles one wrap when the system has been up for over 49 days.
        return static_cast<qint64>(
            static_cast<DWORD>(GetTickCount64()) - lastInput.dwTime);
    }
#elif defined(MATTERLEAST_HAVE_XSS)
    // XScreenSaver only observes the real X11 session. An XWayland display
    // under Wayland is not a reliable whole-desktop idle timer.
    if (QGuiApplication::platformName() == QLatin1String("xcb")
        && qEnvironmentVariable("XDG_SESSION_TYPE").compare(
               QLatin1String("wayland"), Qt::CaseInsensitive) != 0) {
        static Display* display = XOpenDisplay(nullptr);
        if (display) {
            XScreenSaverInfo* info = XScreenSaverAllocInfo();
            if (info) {
                const bool ok = XScreenSaverQueryInfo(
                    display, DefaultRootWindow(display), info) != 0;
                const qint64 idle = ok ? static_cast<qint64>(info->idle) : -1;
                XFree(info);
                return idle;
            }
        }
    }
#endif
    return -1;
}

} // namespace Mattermost
