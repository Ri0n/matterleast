#pragma once

#include <QVariantHash>
#include <QtPlugin>

namespace MatterLeast::PluginApi {

// Optional scoped writeback host. Only the owning plugin's declared settings
// are accepted; the host validates, applies and persists the complete batch.
// Call from the plugin's UI thread after enable(), never from setSettingValue().
class PluginSettingsAccessingHost
{
public:
    virtual ~PluginSettingsAccessingHost() = default;
    virtual bool setValues(const QVariantHash& values) = 0;
};

class PluginSettingsAccessor
{
public:
    virtual ~PluginSettingsAccessor() = default;
    virtual void setPluginSettingsAccessingHost(PluginSettingsAccessingHost* host) = 0;
};

} // namespace MatterLeast::PluginApi

#define MATTERLEAST_PLUGIN_SETTINGS_ACCESSOR_IID "io.github.Ri0n.MatterLeast.PluginSettingsAccessor/1.0"
Q_DECLARE_INTERFACE(MatterLeast::PluginApi::PluginSettingsAccessor, MATTERLEAST_PLUGIN_SETTINGS_ACCESSOR_IID)
