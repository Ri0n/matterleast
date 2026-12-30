#include "PluginManager.h"

#include <algorithm>
#include <utility>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLibrary>
#include <QPointer>
#include <QStandardPaths>
#include <QSet>
#include <QTemporaryDir>

#include "PluginHost.h"
#include "PluginSignature.h"
#include "application/ApplicationRuntime.h"
#include "backend/Backend.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/types/BackendUser.h"
#include "backend/types/BackendPost.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ConversationReference.h"
#include "options/MLOptions.h"
#include "plugins/api/CallsHostInterface.h"
#include "plugins/api/CallsHostAccessor.h"
#include "plugins/api/PluginInterface.h"
#include "plugins/api/CallsProviderInterface.h"
#include "plugins/api/ConversationAccessingHost.h"
#include "plugins/api/HeaderMenuInterface.h"
#include "plugins/api/PluginSettingsInterface.h"

namespace Mattermost {
namespace {

const QString ManagerObjectName = QStringLiteral("matterleastPluginManager");
// Preserve the optional application-wide lookup without QObject ownership
// or a recursive child search. Only the composition root owns the manager.
QPointer<PluginManager> currentManager;

bool nativePluginLoadingDisabled()
{
#ifdef MATTERLEAST_NATIVE_PLUGINS_DISABLED
    return true; // Enforced by the executable's build configuration.
#else
    const QCoreApplication* app = QCoreApplication::instance();
    return qEnvironmentVariable("MATTERLEAST_DISABLE_NATIVE_PLUGINS") == QLatin1String("1")
        || (app && app->arguments().contains(QStringLiteral("--disable-native-plugins")));
#endif
}

QString pluginEnabledOption(const QString& pluginId)
{
    return QStringLiteral("plugins/") + pluginId + QStringLiteral("/enabled");
}

QString pluginSettingOption(const QString& pluginId, const QString& key)
{
    return QStringLiteral("plugins/") + pluginId + QStringLiteral("/settings/") + key;
}

QVariant normalizeStoredSetting(const QVariantHash& descriptor, const QVariant& stored)
{
    const QString type = descriptor.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("integer")) {
        bool ok = false;
        const int number = stored.toInt(&ok);
        return ok ? QVariant(number) : QVariant();
    }
    if (type == QLatin1String("boolean")) {
        if (stored.userType() == QMetaType::Bool) {
            return stored;
        }
        const QString text = stored.toString().trimmed().toLower();
        if (text == QLatin1String("true") || text == QLatin1String("1")) {
            return QVariant(true);
        }
        if (text == QLatin1String("false") || text == QLatin1String("0")) {
            return QVariant(false);
        }
    }
    return {};
}

bool validSettingValue(const QVariantHash& descriptor, const QVariant& value)
{
    const QString key = descriptor.value(QStringLiteral("key")).toString();
    if (key.isEmpty() || key.contains(QLatin1Char('/'))) {
        return false;
    }
    const QString type = descriptor.value(QStringLiteral("type")).toString();
    const QVariant fallback = descriptor.value(QStringLiteral("default"));
    if (type == QLatin1String("integer")) {
        if (value.userType() != QMetaType::Int ||
            fallback.userType() != QMetaType::Int) {
            return false;
        }
        const int minimum = descriptor.value(QStringLiteral("minimum")).toInt();
        const int maximum = descriptor.value(QStringLiteral("maximum")).toInt();
        return minimum <= maximum && value.toInt() >= minimum
            && value.toInt() <= maximum;
    }
    if (type == QLatin1String("boolean")) {
        return value.userType() == QMetaType::Bool
            && fallback.userType() == QMetaType::Bool;
    }
    return false;
}

QList<QVariantHash> validatedHeaderActions(const QList<QVariantHash>& descriptors,
                                          const QString& pluginId)
{
    QList<QVariantHash> result;
    QSet<QString> ids;
    QHash<QString, QVariantHash> submenus;
    for (const auto& descriptor : descriptors) {
        const auto actionId = descriptor.value(QStringLiteral("id")).toString();
        const auto text = descriptor.value(QStringLiteral("text")).toString().trimmed();
        if (actionId.trimmed().isEmpty() || text.isEmpty() || ids.contains(actionId)) {
            qWarning() << "Ignoring invalid header action from plugin" << pluginId;
            continue;
        }
        if (descriptor.contains(QStringLiteral("submenu"))) {
            const auto group = descriptor.value(QStringLiteral("submenu")).toHash();
            const auto id = group.value(QStringLiteral("id")).toString();
            if (id.trimmed().isEmpty() || group.value(QStringLiteral("text")).toString().trimmed().isEmpty()
                || (submenus.contains(id) && submenus.value(id) != group)) {
                qWarning() << "Ignoring invalid header submenu from plugin" << pluginId;
                continue;
            }
            submenus.insert(id, group);
        }
        ids.insert(actionId);
        result.append(descriptor);
    }
    return result;
}

} // namespace


class PluginManager::ConversationHost final
    : public MatterLeast::PluginApi::ConversationAccessingHost
{
public:
    explicit ConversationHost(AccountManager& accounts)
        : accounts_(accounts) {}

    QString displayName(const QString& conversationId) const override
    {
        Backend* backend = accounts_.activeBackend();
        if (!backend) return {};
        const BackendChannel* channel =
            backend->getStorage().getChannelById(conversationId);
        if (!channel) return {};
        const QString display = channel->localDisplayName().trimmed();
        return display.isEmpty() ? channel->name.trimmed() : display;
    }

    QString reference(const QString& conversationId) const override
    {
        Backend* backend = accounts_.activeBackend();
        if (!backend) return {};
        BackendChannel* channel =
            backend->getStorage().getChannelById(conversationId);
        return channel ? ConversationReference::copyText(*backend, *channel)
                       : QString();
    }

    void open(const QString& conversationId,
              const QString& threadRootId) override
    {
        auto* account = accounts_.account(accounts_.selectedAccountId());
        if (!account || !accounts_.activeBackend()) return;
        auto& navigation = account->navigation();
        if (threadRootId.isEmpty()) navigation.openChannel(conversationId);
        else navigation.openThread(conversationId, threadRootId);
    }

    void openInNewTab(const QString& conversationId,
                      const QString& threadRootId) override
    {
        auto* account = accounts_.account(accounts_.selectedAccountId());
        if (!account || !accounts_.activeBackend()) return;
        auto& navigation = account->navigation();
        if (threadRootId.isEmpty()) navigation.openChannelInTab(conversationId);
        else navigation.openThreadInTab(conversationId, threadRootId);
    }

private:
    AccountManager& accounts_;
};

class PluginManager::CallsHost final : public MatterLeast::PluginApi::CallsHostInterface
{
public:
    explicit CallsHost(PluginManager& manager) : manager_(manager) {}

    bool authenticated(const QString& accountId) const override
    {
        const Backend* backend = manager_.backendForAccount(accountId);
        return backend && backend->loggedIn();
    }

    QString localUserId(const QString& accountId) const override
    {
        const Backend* backend = manager_.backendForAccount(accountId);
        return backend && backend->loggedIn() ? backend->getLoginUser().id : QString();
    }

    QString selectedAccountId() const override
    {
        return manager_.accounts().selectedAccountId();
    }

    QString conversationDisplayName(const QString& accountId,
                                    const QString& channelId) const override
    {
        Backend* backend = manager_.backendForAccount(accountId);
        if (!backend || !backend->loggedIn()) return {};
        const BackendChannel* channel =
            backend->getStorage().getChannelById(channelId);
        if (!channel) return {};
        const QString display = channel->localDisplayName().trimmed();
        return display.isEmpty() ? channel->name.trimmed() : display;
    }

    QString userDisplayName(const QString& accountId,
                            const QString& userId) const override
    {
        Backend* backend = manager_.backendForAccount(accountId);
        if (!backend || !backend->loggedIn()) return {};
        const BackendUser* user = backend->getStorage().getUserById(userId);
        return user ? user->getDisplayName() : QString();
    }

    bool sendSdp(const QString& accountId,
                 const QJsonObject& description) override
    {
        Backend* backend = manager_.backendForAccount(accountId);
        return backend && backend->loggedIn() && backend->sendCallsSdp(description);
    }

    bool sendAction(const QString& accountId, const QString& action,
                    const QJsonObject& data) override
    {
        Backend* backend = manager_.backendForAccount(accountId);
        return backend && backend->loggedIn()
            && backend->sendCallsPluginAction(action, data);
    }

    QString connectionId(const QString& accountId) const override
    {
        const Backend* backend = manager_.backendForAccount(accountId);
        return backend && backend->loggedIn() ? backend->callsConnectionId() : QString();
    }

    void request(const QString& accountId, const QString& method,
                 const QString& relativePath, const QJsonObject& body,
                 QObject* context, Reply completion) override
    {
        Backend* backend = manager_.backendForAccount(accountId);
        if (!backend || !backend->loggedIn()) {
            if (completion && context) {
                completion(0, QJsonObject{{QStringLiteral("error"),
                                           QStringLiteral("Account unavailable")}});
            }
            return;
        }
        backend->requestCallsPlugin(method, relativePath, body, context,
                                    std::move(completion));
    }

    void providerChanged() override
    {
        if (manager_.callsAvailable()) emit manager_.callsSnapshotChanged();
    }

private:
    PluginManager& manager_;
};

PluginManager* PluginManager::instance()
{
    return currentManager.data();
}

PluginManager::PluginManager(ApplicationRuntime* runtime)
    : runtime_(runtime)
    , conversationHost_(std::make_unique<ConversationHost>(runtime->accounts()))
    , callsHost_(std::make_unique<CallsHost>(*this))
{
    setObjectName(ManagerObjectName);
    connect(this, &PluginManager::pluginActivated, this, &PluginManager::watchProviderEvents);
    connect(&accounts(), &AccountManager::accountRegistered, this,
            [this](Backend* backend) {
        if (backend) connectBackendSignals(*backend);
    });
    connect(&accounts(), &AccountManager::accountUnregistered, this,
            [this](Backend* backend) {
        const QString id = backend ? accountId(*backend) : QString();
        if (id.isEmpty()) return;
        if (callsSnapshot().accountId == id) leaveCall(id);
        clearIncomingCalls(id);
    });
    for (Backend* backend : accounts().registeredBackends()) {
        connectBackendSignals(*backend);
    }
    connect(this, &PluginManager::callsSnapshotChanged,
            this, &PluginManager::handleIncomingCallSnapshot);
    connect(this, &PluginManager::callsAvailabilityChanged, this, [this](bool available) {
        if (!available) {
            clearIncomingCalls();
            return;
        }
        for (auto* backend : accounts().registeredBackends())
            backend->checkCallsSupport();
    });
    if (QCoreApplication* app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit,
                this, [this] { shutdown(); });
    }
    Q_ASSERT(!currentManager);
    currentManager = this;
}

AccountManager& PluginManager::accounts() const
{
    return runtime_->accounts();
}

void PluginManager::setWindowVisibilityHost(
    std::unique_ptr<MatterLeast::PluginApi::WindowVisibilityAccessingHost> host)
{
    Q_ASSERT(plugins_.empty());
    if (plugins_.empty())
        visibilityHost_ = std::move(host);
}

void PluginManager::initializePlugins()
{
    loadStandardPlugins();
}

QString PluginManager::accountId(const Backend& backend) const
{
    const Account* account = accounts().accountForBackend(&backend);
    return account ? account->id() : QString();
}

Backend* PluginManager::backendForAccount(const QString& id) const
{
    const Account* account = accounts().account(id);
    return account ? account->backend() : nullptr;
}

void PluginManager::connectBackendSignals(Backend& backend)
{
    const QString id = accountId(backend);
    if (id.isEmpty()) return;

    if (callsAvailable())
        backend.checkCallsSupport();
    connect(&backend, &Backend::onRealtimeRecovered, this, [this, owner = &backend] {
        if (callsAvailable())
            owner->checkCallsSupport();
    });
    connect(&backend, &Backend::onCallsPluginEvent, this,
            [this, id, owner = &backend](const QString& name, const QJsonObject& data,
                                        const QJsonObject& broadcast) {
        if (backendForAccount(id) != owner || !owner->loggedIn()) return;
        if (callsAvailable()) handleIncomingCallEvent(id, name, data, broadcast);
        if (auto* provider = callsProvider()) {
            provider->onServerEvent(id, name, data, broadcast);
        }
    });
    connect(&backend, &Backend::onNewPost, this,
            [this, id, owner = &backend](BackendChannel& channel, const BackendPost& post) {
        if (backendForAccount(id) != owner) return;
        if (post.type == QLatin1String("custom_calls")) {
            announceIncomingCall(id, channel.id);
        }
    });
    connect(&backend, &Backend::callPostEnded, this,
            [this, id, owner = &backend](const QString& channelId, const QString& postId) {
        if (backendForAccount(id) != owner) return;
        const auto key = incomingKey(id, channelId);
        const auto reconciliation = callReconciliations_.constFind(key);
        if (reconciliation != callReconciliations_.cend() && reconciliation->postId == postId)
            callReconciliations_.remove(key);
        if (joiningCall_.accountId == id && joiningCall_.channelId == channelId && joiningCall_.postId == postId)
            cancelExpectedJoin(id, channelId);
        const auto invitation = incomingCalls_.constFind(key);
        if (invitation != incomingCalls_.cend() && invitation->call.postId == postId) {
            endIncomingCall(id, channelId, true);
        }
    });
    // Relay only authenticated terminal call-post metadata, not the chat
    // text or arbitrary edited posts. The provider matches the exact post ID.
    connect(&backend, &Backend::serverPostEdited, this,
            [this, id, owner = &backend](const QString& channelId, const QJsonObject& post) {
        if (backendForAccount(id) != owner || !owner->loggedIn()
            || post.value(QStringLiteral("type")).toString() != QLatin1String("custom_calls"))
            return;
        const auto props = post.value(QStringLiteral("props")).toObject();
        if (props.value(QStringLiteral("end_at")).toVariant().toLongLong() <= 0) return;
        if (auto* provider = callsProvider()) {
            const auto postChannel = post.value(QStringLiteral("channel_id")).toString();
            const auto actualChannel = postChannel.isEmpty() ? channelId : postChannel;
            if (!channelId.isEmpty() && channelId != actualChannel) return;
            const QJsonObject terminal {
                {QStringLiteral("channel_id"), actualChannel},
                {QStringLiteral("id"), post.value(QStringLiteral("id"))},
                {QStringLiteral("type"), post.value(QStringLiteral("type"))},
                {QStringLiteral("props"), QJsonObject {
                    {QStringLiteral("end_at"), props.value(QStringLiteral("end_at"))},
                    {QStringLiteral("call_status"), props.value(QStringLiteral("call_status"))}
                }}
            };
            provider->onServerEvent(id, QStringLiteral("post_edited"),
                {{QStringLiteral("post"), QString::fromUtf8(
                    QJsonDocument(terminal).toJson(QJsonDocument::Compact))}},
                {{QStringLiteral("channel_id"), actualChannel}});
        }
    });
    connect(&backend, &Backend::onWebSocketConnect, this, [this, id, owner = &backend] {
        if (backendForAccount(id) != owner) return;
        if (auto* provider = callsProvider()) provider->onConnectionChanged(id, true);
    });
    connect(&backend, &Backend::onWebSocketDisconnect, this, [this, id, owner = &backend] {
        if (backendForAccount(id) != owner) return;
        clearIncomingCalls(id);
        if (auto* provider = callsProvider()) provider->onConnectionChanged(id, false);
    });
    connect(&backend, &Backend::sessionEnding, this, [this, id, owner = &backend] {
        if (backendForAccount(id) != owner) return;
        leaveCall(id);
        clearIncomingCalls(id);
    });
}

PluginManager::~PluginManager()
{
    if (currentManager.data() == this)
        currentManager.clear();
    shutdown();
}

void PluginManager::shutdown()
{
    if (bundledCalls_) {
        const auto state = callsSnapshot();
        if (state.state != MatterLeast::PluginApi::CallsState::Idle)
            leaveCall(state.accountId);
        if (auto* lifecycle = qobject_cast<MatterLeast::PluginApi::PluginInterface*>(bundledCalls_.get()))
            lifecycle->disable();
        bundledCalls_.reset();
        emit callsAvailabilityChanged(callsAvailable());
    }
    while (!plugins_.empty()) {
        plugins_.pop_back();
    }
}

QStringList PluginManager::pluginSearchPaths() const
{
    QStringList paths;
    const QDir applicationDir(QCoreApplication::applicationDirPath());

#ifdef MATTERLEAST_SYSTEM_PLUGIN_RELATIVE_DIR
    // Installed Linux plugins live in libdir, not alongside /usr/bin.
    // Keep the adjacent directory only for uninstalled developer builds.
#ifdef MATTERLEAST_BUILD_EXECUTABLE_DIR
    if (QDir::cleanPath(applicationDir.absolutePath())
        == QDir::cleanPath(QString::fromLatin1(MATTERLEAST_BUILD_EXECUTABLE_DIR))) {
        paths.push_back(applicationDir.filePath(QStringLiteral("plugins")));
    }
#endif
    paths.push_back(QDir::cleanPath(applicationDir.filePath(
        QString::fromLatin1(MATTERLEAST_SYSTEM_PLUGIN_RELATIVE_DIR))));
#elif defined(Q_OS_MACOS)
    // App bundles put code in Contents/PlugIns, not next to Contents/MacOS.
    const QString bundlePlugins = QDir::cleanPath(
        applicationDir.filePath(QStringLiteral("../PlugIns/matterleast")));
    if (applicationDir.dirName() == QStringLiteral("MacOS"))
        paths.push_back(bundlePlugins);
    else
        paths.push_back(applicationDir.filePath(QStringLiteral("plugins")));
#else
    paths.push_back(applicationDir.filePath(QStringLiteral("plugins")));
#endif

    const QString userData =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!userData.isEmpty()) {
        const QString userPlugins =
            QDir(userData).filePath(QStringLiteral("plugins"));
        if (!paths.contains(userPlugins)) {
            paths.push_back(userPlugins);
        }
    }
    return paths;
}

QString PluginManager::enabledPluginId(const QObject* object) const
{
    for (const auto& host : plugins_)
        if (host && host->isEnabled() && host->instance() == object) return host->id();
    return {};
}

QList<QObject*> PluginManager::enabledPluginObjects() const
{
    QList<QObject*> result;
    for (const auto& host : plugins_) {
        if (host && host->isEnabled() && host->instance())
            result.push_back(host->instance());
    }
    return result;
}

void PluginManager::loadStandardPlugins()
{
    // No metadata parsing or QPluginLoader::instance() for untrusted libraries.
    if (nativePluginLoadingDisabled()) {
        return;
    }
    for (const QString& path : pluginSearchPaths()) {
        const QDir dir(path);
        if (!dir.exists()) {
            continue;
        }

        const QFileInfoList entries = dir.entryInfoList(
            QDir::Files | QDir::NoSymLinks, QDir::Name | QDir::IgnoreCase);
        for (const QFileInfo& entry : entries) {
            if (QLibrary::isLibrary(entry.absoluteFilePath())) {
                loadPluginFile(entry.absoluteFilePath());
            }
        }
    }
}

bool PluginManager::loadPluginFile(const QString& filePath)
{
    if (nativePluginLoadingDisabled()) {
        return false;
    }
    QString loadPath = filePath;
#ifdef MATTERLEAST_TRUSTED_PLUGINS_ONLY
    if (!_verifiedPluginDirectory) {
        _verifiedPluginDirectory = std::make_unique<QTemporaryDir>();
    }
    loadPath = trustedPluginPath(filePath, _verifiedPluginDirectory.get());
    if (loadPath.isEmpty()) {
        qWarning() << "Rejected unsigned or untrusted native plugin:"
                   << QFileInfo(filePath).fileName();
        return false;
    }
#endif
    auto host = std::make_unique<PluginHost>(
        loadPath, *conversationHost_, callsHost_.get(), visibilityHost_.get(),
        [this](const QString& id, const QVariantHash& values) {
            return setPluginSettings(id, values);
        },
        [this](const QString& id) -> PluginCache* {
            auto* account = accounts().account(id);
            return account && !accounts().isRetiring(account->backend()) ? account->pluginCache() : nullptr;
        });
    if (!host->hasValidMetadata()) {
        return false;
    }

    const QString pluginId = host->id();
    const auto duplicate = std::find_if(
        plugins_.cbegin(), plugins_.cend(),
        [&pluginId](const std::unique_ptr<PluginHost>& loaded) {
            return loaded && loaded->id() == pluginId;
        });
    if (duplicate != plugins_.cend()) {
        qWarning() << "Ignoring duplicate plugin id" << pluginId << "from" << filePath;
        return false;
    }

    const bool shouldEnable = MLOptions::instance()->value<bool>(
        pluginEnabledOption(pluginId), true);
    if (shouldEnable && !host->loadAndEnable(
            [this, &pluginId](QObject& object) {
                restorePluginSettings(pluginId, object);
            })) {
        qWarning() << "Discovered MatterLeast plugin but could not enable"
                   << pluginId << "from" << filePath;
    } else if (host->isEnabled()) {
        qInfo() << "Loaded MatterLeast plugin" << host->id()
                << host->version() << "from" << filePath;
    }

    const bool wasAvailable = callsAvailable();
    QObject* activated = host->isEnabled() ? host->instance() : nullptr;
    plugins_.push_back(std::move(host));
    if (activated)
        emit pluginActivated(activated);
    if (callsAvailable() != wasAvailable) {
        emit callsAvailabilityChanged(callsAvailable());
        emit callsSnapshotChanged();
    }
    return true;
}

bool PluginManager::installBundledCallsProvider(std::unique_ptr<QObject> object)
{
    if (!object || callsAvailable()) return false;
    auto* provider = qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(object.get());
    auto* accessor = qobject_cast<MatterLeast::PluginApi::CallsHostAccessor*>(object.get());
    auto* lifecycle = qobject_cast<MatterLeast::PluginApi::PluginInterface*>(object.get());
    if (!provider || !accessor || !lifecycle) return false;
    accessor->setCallsHost(callsHost_.get());
    if (!lifecycle->enable()) return false;
    bundledCalls_ = std::move(object);
    watchProviderEvents(bundledCalls_.get());
    emit callsAvailabilityChanged(true);
    emit callsSnapshotChanged();
    return true;
}

MatterLeast::PluginApi::CallsProviderInterface* PluginManager::callsProvider() const
{
    if (bundledCalls_)
        return qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(bundledCalls_.get());
    for (const auto& host : plugins_) {
        QObject* object = host && host->isEnabled() ? host->instance() : nullptr;
        auto* provider = object
            ? qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(object)
            : nullptr;
        if (provider) {
            return provider;
        }
    }
    return nullptr;
}

void PluginManager::watchProviderEvents(QObject* object)
{
    // Optional QObject signal; keep the published provider ABI unchanged.
    if (object && object->metaObject()->indexOfSignal("outgoingCallDeclined(QString,QString,QString,QString)") >= 0)
        connect(object, SIGNAL(outgoingCallDeclined(QString,QString,QString,QString)),
                this, SLOT(onProviderCallDeclined(QString,QString,QString,QString)), Qt::UniqueConnection);
}

void PluginManager::onProviderCallDeclined(const QString& accountId, const QString& channelId,
                                          const QString& callId, const QString& postId)
{
    auto* provider = callsProvider();
    if (!provider || qobject_cast<MatterLeast::PluginApi::CallsProviderInterface*>(sender()) != provider)
        return;
    const auto snapshot = provider->snapshot();
    auto* backend = backendForAccount(accountId);
    if (!backend || !backend->loggedIn() || callId.isEmpty() || postId.isEmpty()
        || snapshot.accountId != accountId || snapshot.channelId != channelId || snapshot.callId != callId)
        return;
    emit outgoingCallDeclined(accountId, channelId, callId, postId);
}

bool PluginManager::callsAvailable() const
{
    return callsProvider() != nullptr;
}

MatterLeast::PluginApi::CallsSnapshot PluginManager::callsSnapshot() const
{
    if (auto* provider = callsProvider()) {
        return provider->snapshot();
    }
    return {};
}

bool PluginManager::prepareCallAdmission()
{
    using MatterLeast::PluginApi::CallsState;
    auto* provider = callsProvider();
    if (!provider) return false;
    const auto state = provider->snapshot().state;
    if (!MatterLeast::PluginApi::canStartCall(state)) return false;
    if (state == CallsState::Failed && !provider->leaveCall()) return false;
    provider = callsProvider();
    return provider && provider->snapshot().state == CallsState::Idle;
}

bool PluginManager::startCall(const QString& accountId, const QString& channelId)
{
    auto* backend = backendForAccount(accountId);
    if (!backend || !backend->loggedIn() || channelId.isEmpty() || !prepareCallAdmission())
        return false;
    auto* provider = callsProvider();
    return provider && provider->startCall(accountId, channelId);
}

bool PluginManager::joinCall(const QString& accountId, const QString& channelId)
{
    auto* backend = backendForAccount(accountId);
    if (!backend || !backend->loggedIn() || channelId.isEmpty() || !prepareCallAdmission())
        return false;
    auto* provider = callsProvider();
    return provider && provider->joinCall(accountId, channelId);
}

bool PluginManager::leaveCall(const QString& accountId)
{
    auto* provider = callsProvider();
    return provider && provider->snapshot().accountId == accountId
        && provider->leaveCall();
}

bool PluginManager::setCallMicrophoneMuted(bool muted)
{
    auto* provider = callsProvider();
    return provider && provider->setMicrophoneMuted(muted);
}

QList<PluginInfo> PluginManager::pluginInfos() const
{
    QList<PluginInfo> infos;
    infos.reserve(static_cast<int>(plugins_.size()));
    for (const auto& host : plugins_) {
        if (!host) {
            continue;
        }
        PluginInfo info;
        info.id = host->id();
        info.name = host->name();
        info.version = host->version();
        info.filePath = host->filePath();
        info.enabled = host->isEnabled();
        infos.push_back(std::move(info));
    }
    return infos;
}

bool PluginManager::setPluginEnabled(const QString& pluginId, bool enabled)
{
    const auto it = std::find_if(
        plugins_.begin(), plugins_.end(),
        [&pluginId](const std::unique_ptr<PluginHost>& host) {
            return host && host->id() == pluginId;
        });
    if (it == plugins_.end()) {
        return false;
    }

    PluginHost& host = **it;
    const bool wasAvailable = callsAvailable();
    if (host.isEnabled() == enabled) {
        MLOptions::instance()->setValue<bool>(pluginEnabledOption(pluginId), enabled);
        return true;
    }

    const bool lifecycleOk = enabled
        ? host.loadAndEnable([this, &host](QObject& object) {
            restorePluginSettings(host.id(), object);
        })
        : host.disableAndUnload();
    if (!lifecycleOk && host.isEnabled() != enabled) {
        return false;
    }
    if (!lifecycleOk) {
        // disable() has already succeeded, but the operating system may keep
        // the library resident (for example because some external reference is
        // still alive). The plugin is nevertheless logically disabled, so keep
        // the UI and persisted preference aligned with the actual host state.
        qWarning() << "Plugin disabled but its library could not be unloaded:"
                   << pluginId;
    }

    MLOptions::instance()->setValue<bool>(pluginEnabledOption(pluginId), enabled);
    if (enabled && host.instance()) {
        emit pluginActivated(host.instance());
    } else if (!enabled) {
        emit pluginDeactivated();
    }
    if (callsAvailable() != wasAvailable) {
        emit callsAvailabilityChanged(callsAvailable());
    }
    emit callsSnapshotChanged();
    return true;
}

void PluginManager::restorePluginSettings(const QString& pluginId, QObject& object)
{
    auto* settings = qobject_cast<
        MatterLeast::PluginApi::PluginSettingsInterface*>(&object);
    if (!settings) {
        return;
    }
    for (const QVariantHash& descriptor : settings->settingDescriptors()) {
        const QVariant fallback = descriptor.value(QStringLiteral("default"));
        if (!validSettingValue(descriptor, fallback)) {
            qWarning() << "Ignoring invalid plugin setting descriptor:" << pluginId;
            continue;
        }
        const QString key = descriptor.value(QStringLiteral("key")).toString();
        const QVariant stored = normalizeStoredSetting(descriptor,
            MLOptions::instance()->value(pluginSettingOption(pluginId, key),
                                         fallback));
        if (!validSettingValue(descriptor, stored) ||
            !settings->setSettingValue(key, stored)) {
            settings->setSettingValue(key, fallback);
        }
    }
}

QList<QVariantHash> PluginManager::pluginSettings(const QString& pluginId) const
{
    const auto it = std::find_if(plugins_.cbegin(), plugins_.cend(),
        [&pluginId](const std::unique_ptr<PluginHost>& host) {
            return host && host->id() == pluginId && host->isEnabled();
        });
    if (it == plugins_.cend()) {
        return {};
    }
    auto* extension = qobject_cast<MatterLeast::PluginApi::PluginSettingsInterface*>(
        (*it)->instance());
    if (!extension) {
        return {};
    }
    QList<QVariantHash> result;
    for (QVariantHash descriptor : extension->settingDescriptors()) {
        const QVariant fallback = descriptor.value(QStringLiteral("default"));
        if (!validSettingValue(descriptor, fallback)) {
            continue;
        }
        const QString key = descriptor.value(QStringLiteral("key")).toString();
        const QVariant saved = normalizeStoredSetting(descriptor,
            MLOptions::instance()->value(pluginSettingOption(pluginId, key),
                                         fallback));
        descriptor.insert(QStringLiteral("value"),
                          validSettingValue(descriptor, saved) ? saved : fallback);
        result.push_back(std::move(descriptor));
    }
    return result;
}

bool PluginManager::setPluginSetting(const QString& pluginId,
                                     const QString& key, const QVariant& value)
{
    return setPluginSettings(pluginId, {{key, value}});
}

bool PluginManager::setPluginSettings(const QString& pluginId, const QVariantHash& values)
{
    const auto it = std::find_if(plugins_.begin(), plugins_.end(),
        [&pluginId](const std::unique_ptr<PluginHost>& host) {
            return host && host->id() == pluginId && host->isEnabled();
        });
    if (it == plugins_.end() || values.isEmpty())
        return false;
    auto* extension = qobject_cast<MatterLeast::PluginApi::PluginSettingsInterface*>(
        (*it)->instance());
    if (!extension)
        return false;

    // Validate the whole preset before changing any setting, retaining the
    // previous persisted values to restore live state on a rejected batch.
    QVariantHash previous;
    const auto descriptors = pluginSettings(pluginId);
    for (const auto& descriptor : descriptors) {
        const auto key = descriptor.value(QStringLiteral("key")).toString();
        if (values.contains(key)) {
            if (!validSettingValue(descriptor, values.value(key)))
                return false;
            previous.insert(key, descriptor.value(QStringLiteral("value")));
        }
    }
    if (previous.size() != values.size())
        return false;
    QStringList applied;
    for (auto value = values.cbegin(); value != values.cend(); ++value) {
        if (!extension->setSettingValue(value.key(), value.value())) {
            for (const auto& key : applied) {
                if (!extension->setSettingValue(key, previous.value(key)))
                    qWarning() << "Plugin rejected rollback of setting" << pluginId << key;
            }
            return false;
        }
        applied.append(value.key());
    }
    for (auto value = values.cbegin(); value != values.cend(); ++value)
        MLOptions::instance()->setValue(pluginSettingOption(pluginId, value.key()), value.value());
    return true;
}

QStringList PluginManager::loadedPluginIds() const
{
    QStringList ids;
    for (const auto& host : plugins_) {
        if (host && host->isEnabled()) {
            ids.push_back(host->id());
        }
    }
    return ids;
}

QList<PluginManager::HeaderMenuAction> PluginManager::headerMenuActions(
    const QVariantHash& context) const
{
    QList<HeaderMenuAction> result;
    for (const auto& host : plugins_) {
        QObject* object = host && host->isEnabled() ? host->instance() : nullptr;
        auto* extension = object
            ? qobject_cast<MatterLeast::PluginApi::HeaderMenuInterface*>(object)
            : nullptr;
        if (!extension)
            continue;

        const auto descriptors = validatedHeaderActions(extension->headerMenuActions(context), host->id());
        for (const auto& descriptor : descriptors)
            result.push_back({host->id(), descriptor.value(QStringLiteral("id")).toString(), descriptor});
    }
    return result;
}

void PluginManager::triggerHeaderMenuAction(
    const QString& pluginId, const QString& actionId,
    const QVariantHash& context, bool checked)
{
    const auto currentHost = std::find_if(plugins_.cbegin(), plugins_.cend(),
        [&pluginId](const std::unique_ptr<PluginHost>& candidate) {
            return candidate && candidate->id() == pluginId && candidate->isEnabled();
        });
    if (currentHost == plugins_.cend())
        return;

    auto* current = qobject_cast<MatterLeast::PluginApi::HeaderMenuInterface*>(
        (*currentHost)->instance());
    if (!current)
        return;
    // A menu can outlive the availability of a plugin action (for example
    // when the holiday season ends, or settings change while it is open).
    const auto descriptors = validatedHeaderActions(current->headerMenuActions(context), pluginId);
    for (const auto& descriptor : descriptors) {
        if (descriptor.value(QStringLiteral("id")).toString() == actionId
            && !descriptor.value(QStringLiteral("text")).toString().trimmed().isEmpty()) {
            if (descriptor.value(QStringLiteral("enabled"), true).toBool())
                current->headerMenuActionTriggered(actionId, context,
                    descriptor.value(QStringLiteral("checkable"), false).toBool() && checked);
            return;
        }
    }
}

} // namespace Mattermost
