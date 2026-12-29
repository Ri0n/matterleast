#include <QObject>
#include "plugins/api/AccountCacheAccessor.h"

#include "plugins/api/ConversationAccessor.h"
#include "plugins/api/ConversationAccessingHost.h"
#include "plugins/api/ConversationMenuInterface.h"
#include "plugins/api/HeaderMenuInterface.h"
#include "plugins/api/PluginInterface.h"
#include "plugins/api/ProfileAvatarOverlayInterface.h"
#include "plugins/api/PluginSettingsInterface.h"
#include "plugins/api/PluginSettingsAccessor.h"
#include "plugins/api/WindowVisibilityAccessor.h"

class TestConversationPlugin final
    : public QObject
    , public MatterLeast::PluginApi::PluginInterface
    , public MatterLeast::PluginApi::AccountCacheAccessor
    , public MatterLeast::PluginApi::ConversationAccessor
    , public MatterLeast::PluginApi::ConversationMenuInterface
    , public MatterLeast::PluginApi::HeaderMenuInterface
    , public MatterLeast::PluginApi::ProfileAvatarOverlayInterface
    , public MatterLeast::PluginApi::PluginSettingsInterface
    , public MatterLeast::PluginApi::PluginSettingsAccessor
    , public MatterLeast::PluginApi::WindowVisibilityAccessor
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID MATTERLEAST_PLUGIN_IID FILE "TestConversationPlugin.json")
    Q_INTERFACES(MatterLeast::PluginApi::PluginInterface)
    Q_INTERFACES(MatterLeast::PluginApi::AccountCacheAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::ConversationAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::ConversationMenuInterface)
    Q_INTERFACES(MatterLeast::PluginApi::HeaderMenuInterface)
    Q_INTERFACES(MatterLeast::PluginApi::ProfileAvatarOverlayInterface)
    Q_INTERFACES(MatterLeast::PluginApi::PluginSettingsInterface)
    Q_INTERFACES(MatterLeast::PluginApi::PluginSettingsAccessor)
    Q_INTERFACES(MatterLeast::PluginApi::WindowVisibilityAccessor)

    MatterLeast::PluginApi::AccountCacheHost* cache_ = nullptr;
public:
    void setAccountCacheHost(MatterLeast::PluginApi::AccountCacheHost* host) override { cache_ = host; }

    Q_INVOKABLE bool cacheProbe()
    {
        const QString id = QStringLiteral("account-a");
        const QJsonObject value{{"version", 1}, {"item", QStringLiteral("item-a")}};
        return cache_ && !cache_->replace("account-b", value) && cache_->replace(id, value)
            && cache_->read(id) == value && cache_->read("account-b").isEmpty();
    }

    void setPluginSettingsAccessingHost(MatterLeast::PluginApi::PluginSettingsAccessingHost* host) override
    {
        settingsHost_ = host;
    }

    QList<QVariantHash> settingDescriptors() const override
    {
        return {{
            {QStringLiteral("key"), QStringLiteral("probe")},
            {QStringLiteral("title"), QStringLiteral("Probe value")},
            {QStringLiteral("type"), QStringLiteral("integer")},
            {QStringLiteral("default"), 10},
            {QStringLiteral("minimum"), 1},
            {QStringLiteral("maximum"), 100}
        }};
    }

    bool setSettingValue(const QString& key, const QVariant& value) override
    {
        if (key != QLatin1String("probe") || value.userType() != QMetaType::Int
            || value.toInt() < 1 || value.toInt() > 100) {
            return false;
        }
        _probe = value.toInt();
        return true;
    }

    bool enable() override
    {
        setProperty("probeAtEnable", _probe);
        setProperty("visibilityHostAtEnable", visibilityHost_ != nullptr);
        enabled_ = host_ != nullptr;
        setProperty("headerVisible", true);
        setProperty("headerSubmenu", false);
        setProperty("invalidBatch", false);
        setProperty("headerChecked", false);
        setProperty("headerInvocations", 0);
        setProperty("profileAvatarAttachments", 0);
        return enabled_;
    }

    bool disable() override
    {
        enabled_ = false;
        return true;
    }

    void setConversationAccessingHost(
        MatterLeast::PluginApi::ConversationAccessingHost* host) override
    {
        host_ = host;
    }

    void setWindowVisibilityAccessingHost(
        MatterLeast::PluginApi::WindowVisibilityAccessingHost* host) override
    {
        visibilityHost_ = host;
    }

    QList<QVariantHash> conversationMenuActions(
        const QString& conversationId,
        const QString&) const override
    {
        if (!enabled_ || !host_) {
            return {};
        }

        QVariantHash action;
        action.insert(QStringLiteral("id"), QStringLiteral("probe.open"));
        action.insert(QStringLiteral("text"), QStringLiteral("Probe conversation"));
        action.insert(QStringLiteral("enabled"),
                      host_->reference(conversationId)
                          == QStringLiteral("ref:") + conversationId);
        return {action};
    }

    void conversationMenuActionTriggered(
        const QString& actionId,
        const QString& conversationId,
        const QString& threadRootId,
        bool) override
    {
        if (enabled_ && host_ && actionId == QStringLiteral("probe.open")) {
            host_->open(conversationId, threadRootId);
        }
    }

    QList<QVariantHash> headerMenuActions(const QVariantHash& context) const override
    {
        if (!enabled_ || !property("headerVisible").toBool())
            return {};
        if (property("headerSubmenu").toBool()) {
            const QVariantHash submenu{
                {QStringLiteral("id"), QStringLiteral("probe.submenu")},
                {QStringLiteral("text"), QStringLiteral("Preset")},
                {QStringLiteral("exclusive"), true}
            };
            const auto action = [&](const QString& id, const QString& title, int value) {
                return QVariantHash{
                    {QStringLiteral("id"), id},
                    {QStringLiteral("text"), title},
                    {QStringLiteral("submenu"), submenu},
                    {QStringLiteral("checkable"), true},
                    {QStringLiteral("checked"), _probe == value}
                };
            };
            return {action(QStringLiteral("probe.low"), QStringLiteral("Low"), 20),
                    action(QStringLiteral("probe.high"), QStringLiteral("High"), 80)};
        }
        return {{
            {QStringLiteral("id"), QStringLiteral("probe.header")},
            {QStringLiteral("text"), context.value(QStringLiteral("location")).toString()},
            {QStringLiteral("checkable"), true},
            {QStringLiteral("checked"), property("headerChecked")}
        }};
    }

    void headerMenuActionTriggered(const QString& id, const QVariantHash& context,
                                   bool checked) override
    {
        setProperty("lastHeaderContext", context);
        if (id == QLatin1String("probe.low") || id == QLatin1String("probe.high")) {
            QVariantHash values{{QStringLiteral("probe"), id == QLatin1String("probe.low") ? 20 : 80}};
            if (property("invalidBatch").toBool())
                values.insert(QStringLiteral("unknown"), 1);
            setProperty("settingsAccepted", settingsHost_ && settingsHost_->setValues(values));
        }
        setProperty("headerChecked", checked);
        setProperty("headerInvocations", property("headerInvocations").toInt() + 1);
    }

    void attachToProfileAvatar(QWidget* avatar) override
    {
        if (enabled_ && avatar)
            setProperty("profileAvatarAttachments", property("profileAvatarAttachments").toInt() + 1);
    }

private:
    MatterLeast::PluginApi::ConversationAccessingHost* host_ = nullptr;
    MatterLeast::PluginApi::PluginSettingsAccessingHost* settingsHost_ = nullptr;
    MatterLeast::PluginApi::WindowVisibilityAccessingHost* visibilityHost_ = nullptr;
    bool enabled_ = false;
    int _probe = 10;
};

#include "TestConversationPlugin.moc"
