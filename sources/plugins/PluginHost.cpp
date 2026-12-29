#include "PluginHost.h"
#include "backend/PluginCache.h"
#include <QThread>

#include <utility>

#include <QDebug>
#include <QJsonObject>
#include <QLibrary>

#include "plugins/api/CallsHostAccessor.h"
#include "plugins/api/ConversationAccessor.h"
#include "plugins/api/WindowVisibilityAccessor.h"
#include "plugins/api/PluginInterface.h"

namespace Mattermost {

PluginHost::PluginHost(
    QString filePath,
    MatterLeast::PluginApi::ConversationAccessingHost& conversationHost,
    MatterLeast::PluginApi::CallsHostInterface* callsHost,
    MatterLeast::PluginApi::WindowVisibilityAccessingHost* visibilityHost,
    SettingsWriter settingsWriter, CacheLookup cacheLookup)
    : filePath_(std::move(filePath))
    , loader_(filePath_)
    , conversationHost_(conversationHost)
    , callsHost_(callsHost)
    , visibilityHost_(visibilityHost)
    , settingsWriter_(std::move(settingsWriter))
    , cacheLookup_(std::move(cacheLookup))
{
    // QPluginLoader sets PreventUnloadHint by default since Qt 5.7. MatterLeast
    // deliberately supports a real disable/unload lifecycle, so do not leave a
    // disabled plugin resident merely because of Qt's default load hint.
    loader_.setLoadHints(loader_.loadHints() & ~QLibrary::PreventUnloadHint);
    readMetadata();
}

PluginHost::~PluginHost()
{
    if (!disableAndUnload() && loader_.isLoaded()) {
        qWarning() << "Plugin refused clean shutdown:" << filePath_;
    }
}

void PluginHost::readMetadata()
{
    const QJsonObject root = loader_.metaData();
    const QJsonObject metadata = root.value(QStringLiteral("MetaData")).toObject();

    id_ = metadata.value(QStringLiteral("id")).toString().trimmed();
    name_ = metadata.value(QStringLiteral("name")).toString().trimmed();
    version_ = metadata.value(QStringLiteral("version")).toString().trimmed();

    validMetadata_ = !id_.isEmpty() && !name_.isEmpty();
}

void PluginHost::injectAccessors(QObject& object)
{
    if (auto* accessor = qobject_cast<MatterLeast::PluginApi::ConversationAccessor*>(&object)) {
        accessor->setConversationAccessingHost(&conversationHost_);
    }
    if (auto* callsAccessor =
            qobject_cast<MatterLeast::PluginApi::CallsHostAccessor*>(&object)) {
        callsAccessor->setCallsHost(callsHost_);
    }
    if (auto* accessor = qobject_cast<MatterLeast::PluginApi::WindowVisibilityAccessor*>(&object))
        accessor->setWindowVisibilityAccessingHost(visibilityHost_);
    if (auto* accessor = qobject_cast<MatterLeast::PluginApi::PluginSettingsAccessor*>(&object))
        accessor->setPluginSettingsAccessingHost(settingsWriter_ ? this : nullptr);
    if (auto* accessor = qobject_cast<MatterLeast::PluginApi::AccountCacheAccessor*>(&object))
        accessor->setAccountCacheHost(cacheLookup_ ? this : nullptr);
}

void PluginHost::detachAccessors(QObject& object)
{
    if (auto* accessor = qobject_cast<MatterLeast::PluginApi::AccountCacheAccessor*>(&object))
        accessor->setAccountCacheHost(nullptr);
    if (auto* accessor = qobject_cast<MatterLeast::PluginApi::PluginSettingsAccessor*>(&object))
        accessor->setPluginSettingsAccessingHost(nullptr);
}

PluginCache* PluginHost::cacheFor(const QString& accountId) const
{
    if (QThread::currentThread() != loader_.thread() || !enabled_ || !cacheLookup_ || accountId.isEmpty())
        return nullptr;
    return cacheLookup_(accountId);
}

QJsonObject PluginHost::read(const QString& accountId) const
{
    auto* cache = cacheFor(accountId);
    return cache ? cache->read(id_) : QJsonObject{};
}

bool PluginHost::replace(const QString& accountId, const QJsonObject& data)
{
    auto* cache = cacheFor(accountId);
    return cache && cache->replace(id_, data);
}

bool PluginHost::setValues(const QVariantHash& values)
{
    return enabled_ && settingsWriter_ && settingsWriter_(id_, values);
}

bool PluginHost::loadAndEnable(const std::function<void(QObject&)>& prepare)
{
    if (enabled_) {
        return true;
    }
    if (!validMetadata_) {
        qWarning() << "Ignoring plugin with incomplete metadata:" << filePath_;
        return false;
    }

    QObject* object = loader_.instance();
    if (!object) {
        qWarning() << "Failed to load plugin" << filePath_ << ':' << loader_.errorString();
        return false;
    }

    auto* plugin = qobject_cast<MatterLeast::PluginApi::PluginInterface*>(object);
    if (!plugin) {
        qWarning() << "Library is not a MatterLeast plugin:" << filePath_;
        loader_.unload();
        return false;
    }

    injectAccessors(*object);
    if (prepare) {
        prepare(*object);
    }
    if (!plugin->enable()) {
        qWarning() << "Plugin enable failed:" << id_;
        detachAccessors(*object);
        loader_.unload();
        return false;
    }

    pluginObject_ = object;
    plugin_ = plugin;
    enabled_ = true;
    return true;
}

bool PluginHost::disableAndUnload()
{
    if (enabled_) {
        if (!plugin_ || !plugin_->disable()) {
            return false;
        }
        enabled_ = false;
        detachAccessors(*pluginObject_);
    }

    pluginObject_ = nullptr;
    plugin_ = nullptr;
    if (loader_.isLoaded()) {
        return loader_.unload();
    }
    return true;
}

} // namespace Mattermost
