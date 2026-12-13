#pragma once

#include <functional>
#include <QObject>
#include <QtPlugin>

class QWidget;

namespace MatterLeast::PluginApi {

enum class WindowVisibility {
    Unknown,  // Do not suspend solely because visibility cannot be determined.
    Visible,  // At least some content may be visible.
    Hidden,   // Explicitly hidden or minimized.
    Occluded  // Platform reports the window is not exposed.
};

class WindowVisibilityAccessingHost
{
public:
    using Observer = std::function<void(WindowVisibility)>;
    virtual ~WindowVisibilityAccessingHost() = default;

    // GUI thread only. Observe the widget's top-level window. Initial state
    // is delivered synchronously; subsequent notifications are direct and
    // scoped to context. Destroy context or disconnect before plugin unload.
    virtual QMetaObject::Connection observeWindow(QWidget* window, QObject* context,
                                                   Observer observer) = 0;

    // Optional compositor-paced presentation, on the GUI thread. A valid
    // connection receives frame permission after requestFrame(); requests for
    // the same top-level window coalesce. No permission is promised while
    // occluded. Unsupported hosts return an empty connection / false.
    using FrameObserver = std::function<void()>;
    virtual QMetaObject::Connection observeFrames(QWidget*, QObject*, FrameObserver) { return {}; }
    virtual bool requestFrame(QWidget*) { return false; }
};

} // namespace MatterLeast::PluginApi

#define MATTERLEAST_WINDOW_VISIBILITY_ACCESSING_HOST_IID \
    "io.github.Ri0n.MatterLeast.WindowVisibilityAccessingHost/1.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::WindowVisibilityAccessingHost,
                    MATTERLEAST_WINDOW_VISIBILITY_ACCESSING_HOST_IID)
