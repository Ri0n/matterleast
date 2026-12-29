#pragma once

#include <functional>
#include <memory>

#include <QJsonObject>
#include <QObject>
#include <QPluginLoader>
#include <QString>

#include "plugins/api/AccountCacheAccessor.h"
#include "plugins/api/CallsHostInterface.h"
#include "plugins/api/ConversationAccessingHost.h"
#include "plugins/api/PluginInterface.h"
#include "plugins/api/PluginSettingsAccessor.h"
#include "plugins/api/WindowVisibilityAccessingHost.h"

namespace Mattermost {

class PluginCache;
class PluginHost final : private MatterLeast::PluginApi::PluginSettingsAccessingHost,
                         private MatterLeast::PluginApi::AccountCacheHost
{
public:
    using CacheLookup = std::function<PluginCache*(const QString&)>;
    using SettingsWriter = std::function<bool(const QString&, const QVariantHash&)>;
    PluginHost(QString filePath,
               MatterLeast::PluginApi::ConversationAccessingHost& conversationHost,
               MatterLeast::PluginApi::CallsHostInterface* callsHost = nullptr,
               MatterLeast::PluginApi::WindowVisibilityAccessingHost* visibilityHost = nullptr,
               SettingsWriter settingsWriter = {}, CacheLookup cacheLookup = {});
    ~PluginHost();

    PluginHost(const PluginHost&) = delete;
    PluginHost& operator=(const PluginHost&) = delete;

    /** Optional preparation runs after accessor injection but before enable(). */
    bool loadAndEnable(const std::function<void(QObject&)>& prepare = {});
    bool disableAndUnload();

    bool isEnabled() const { return enabled_; }
    bool hasValidMetadata() const { return validMetadata_; }
    const QString& id() const { return id_; }
    const QString& name() const { return name_; }
    const QString& version() const { return version_; }
    const QString& filePath() const { return filePath_; }
    QObject* instance() const { return pluginObject_; }

private:
    void readMetadata();
    void injectAccessors(QObject& object);
    bool setValues(const QVariantHash& values) override;

    QJsonObject read(const QString& accountId) const override;
    bool replace(const QString& accountId, const QJsonObject& data) override;
    PluginCache* cacheFor(const QString& accountId) const;
    void detachAccessors(QObject& object);

    QString filePath_;
    QPluginLoader loader_;
    MatterLeast::PluginApi::ConversationAccessingHost& conversationHost_;
    MatterLeast::PluginApi::CallsHostInterface* callsHost_ = nullptr;
    MatterLeast::PluginApi::WindowVisibilityAccessingHost* visibilityHost_ = nullptr;
    SettingsWriter settingsWriter_;
    CacheLookup cacheLookup_;
    QObject* pluginObject_ = nullptr;
    MatterLeast::PluginApi::PluginInterface* plugin_ = nullptr;
    QString id_;
    QString name_;
    QString version_;
    bool validMetadata_ = false;
    bool enabled_ = false;
};

} // namespace Mattermost
