#pragma once

#include <QtPlugin>

namespace MatterLeast::PluginApi {

class WindowVisibilityAccessingHost;

class WindowVisibilityAccessor
{
public:
    virtual ~WindowVisibilityAccessor() = default;
    virtual void setWindowVisibilityAccessingHost(WindowVisibilityAccessingHost* host) = 0;
};

} // namespace MatterLeast::PluginApi

#define MATTERLEAST_WINDOW_VISIBILITY_ACCESSOR_IID \
    "io.github.Ri0n.MatterLeast.WindowVisibilityAccessor/1.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::WindowVisibilityAccessor,
                    MATTERLEAST_WINDOW_VISIBILITY_ACCESSOR_IID)
