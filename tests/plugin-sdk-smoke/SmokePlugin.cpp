#include <QObject>

#include <matterleast/plugin/PluginInterface.h>
#include <matterleast/plugin/HeaderMenuInterface.h>
#include <matterleast/plugin/PluginSettingsAccessor.h>
#include <matterleast/plugin/ProfileAvatarOverlayInterface.h>
#include <matterleast/plugin/WindowVisibilityAccessor.h>
#include <matterleast/plugin/WindowVisibilityAccessingHost.h>

class SmokePlugin final
    : public QObject
    , public MatterLeast::PluginApi::PluginInterface
    , public MatterLeast::PluginApi::HeaderMenuInterface
    , public MatterLeast::PluginApi::PluginSettingsAccessor
    , public MatterLeast::PluginApi::ProfileAvatarOverlayInterface
    , public MatterLeast::PluginApi::WindowVisibilityAccessor
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "SmokePlugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface)
    Q_INTERFACES(MatterLeast::PluginApi::HeaderMenuInterface)
    Q_INTERFACES(MatterLeast::PluginApi::PluginSettingsAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::ProfileAvatarOverlayInterface)
    Q_INTERFACES(MatterLeast::PluginApi::WindowVisibilityAccessor)

public:
    void setPluginSettingsAccessingHost(MatterLeast::PluginApi::PluginSettingsAccessingHost*) override {}
    void setWindowVisibilityAccessingHost(MatterLeast::PluginApi::WindowVisibilityAccessingHost*) override {}
    QList<QVariantHash> headerMenuActions(const QVariantHash&) const override { return {}; }
    void headerMenuActionTriggered(const QString&, const QVariantHash&, bool) override {}
    void attachToProfileAvatar(QWidget*) override {}
    bool enable() override { return true; }
    bool disable() override { return true; }
};

#include "SmokePlugin.moc"
