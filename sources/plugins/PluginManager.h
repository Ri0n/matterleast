#pragma once

#include <memory>
#include <functional>
#include <vector>

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantHash>

#include "plugins/api/CallsTypes.h"

class QTemporaryDir;

namespace MatterLeast::PluginApi {
class CallsProviderInterface;
class WindowVisibilityAccessingHost;
}

namespace Mattermost {

class Backend;
class AccountManager;
class ApplicationRuntime;
class PluginHost;

struct PluginInfo
{
    QString id;
    QString name;
    QString version;
    QString filePath;
    bool enabled = false;
};

struct IncomingCall {
    QString accountId;
    QString id;
    QString channelId;
    QString postId;
    QString threadId;
    QString ownerId;
};

class PluginManager final : public QObject
{
    Q_OBJECT
public:
    // Optional: tests may construct widgets without the application plugin service.
    static PluginManager* instance();
    explicit PluginManager(ApplicationRuntime* runtime);
    ~PluginManager() override;
    // Called after application options/configuration are initialized.
    void initializePlugins();
    // Optional frontend host, installed before initializePlugins().
    void setWindowVisibilityHost(std::unique_ptr<MatterLeast::PluginApi::WindowVisibilityAccessingHost> host);
    // Explicitly compiled-in provider supplied by the application root;
    // never loads a native library or relaxes signature verification.
    bool installBundledCallsProvider(std::unique_ptr<QObject> provider);

    // Semantic action descriptors and invocation; no GUI objects are created.
    struct HeaderMenuAction {
        QString pluginId;
        QString actionId;
        QVariantHash descriptor;
    };
    QList<HeaderMenuAction> headerMenuActions(const QVariantHash& context) const;
    void triggerHeaderMenuAction(const QString& pluginId, const QString& actionId,
                                 const QVariantHash& context, bool checked);
    QString enabledPluginId(const QObject* object) const;
    QList<QObject*> enabledPluginObjects() const;

    QList<PluginInfo> pluginInfos() const;
    bool setPluginEnabled(const QString& pluginId, bool enabled);
    /** Descriptors include the persisted value; only enabled plugins expose settings. */
    QList<QVariantHash> pluginSettings(const QString& pluginId) const;
    bool setPluginSetting(const QString& pluginId,
                          const QString& key, const QVariant& value);
    QStringList loadedPluginIds() const;
    QStringList pluginSearchPaths() const;

    /** Calls capability is absent when no enabled Calls provider is loaded. */
    bool callsAvailable() const;
    MatterLeast::PluginApi::CallsSnapshot callsSnapshot() const;
    QString accountId(const Backend& backend) const;
    bool startCall(const QString& accountId, const QString& channelId);
    bool joinCall(const QString& accountId, const QString& channelId);
    bool leaveCall(const QString& accountId);
    bool setCallMicrophoneMuted(bool muted);
    // Card actions distinguish the server post lifecycle from a pending invitation.
    QString callCardAction(const QString& accountId, const QString& channelId,
                           const QString& postId, bool ended) const;
    bool activateCallCard(const QString& accountId, const QString& channelId,
                          const QString& postId, const QString& action,
                          QObject* context, std::function<bool()> stillWanted = {},
                          std::function<void(bool)> completed = {});
    QString incomingCallForPost(const QString& accountId,
                                const QString& postId) const;
    // A push can only request reconciliation of an authenticated live call.
    void reconcileIncomingCall(const QString& accountId, const QString& channelId,
                               const QString& postId);
    void answerIncomingCall(const QString& accountId,
                            const QString& callId, bool accept);

signals:
    void pluginActivated(QObject* object);
    void pluginDeactivated();
    void callsAvailabilityChanged(bool available);
    void callsSnapshotChanged();
    void incomingCallStarted(const IncomingCall& call);
    void incomingCallClosed(const QString& accountId, const QString& callId);
    void incomingCallMissed(const IncomingCall& call);
    void outgoingCallDeclined(const QString& accountId, const QString& channelId,
                              const QString& callId, const QString& postId);
    void incomingCallAnswerFailed(const QString& accountId, const QString& callId);

private slots:
    void onProviderCallDeclined(const QString& accountId, const QString& channelId,
                                const QString& callId, const QString& postId);
private:
    void watchProviderEvents(QObject* object);
    class ConversationHost;
    class CallsHost;
    struct IncomingInvitation {
        IncomingCall call;
        qint64 startAt = 0;
        bool pending = true;
        bool announced = false;
        bool checking = false;
    };

    static QString incomingKey(const QString& accountId, const QString& channelId);
    Backend* backendForAccount(const QString& accountId) const;
    bool prepareCallAdmission();
    void handleIncomingCallEvent(const QString& accountId,
                                 const QString& name, const QJsonObject& data,
                                 const QJsonObject& broadcast);
    void announceIncomingCall(const QString& accountId, const QString& channelId);
    void closeIncomingCall(const QString& accountId, const QString& channelId);
    void endIncomingCall(const QString& accountId, const QString& channelId, bool serverEnded = false);
    void clearIncomingCalls(const QString& accountId = {});
    void handleIncomingCallSnapshot();
    void cancelExpectedJoin(const QString& accountId, const QString& channelId);
    QHash<QString, IncomingInvitation> incomingCalls_;
    IncomingCall joiningCall_;
    struct CallReconciliation { QString postId; quint64 serial; };
    QHash<QString, CallReconciliation> callReconciliations_;
    quint64 callReconciliationSerial_ = 0;
    quint64 incomingCallsGeneration_ = 0; // Global plugin disable.
    QHash<QString, quint64> incomingCallsAccountGeneration_;

    void connectBackendSignals(Backend& backend);
    void restorePluginSettings(const QString& pluginId, QObject& object);
    bool setPluginSettings(const QString& pluginId, const QVariantHash& values);
    void loadStandardPlugins();
    bool loadPluginFile(const QString& filePath);
    void shutdown();
    MatterLeast::PluginApi::CallsProviderInterface* callsProvider() const;

    AccountManager& accounts() const;
    ApplicationRuntime* const runtime_;
    std::unique_ptr<ConversationHost> conversationHost_;
    std::unique_ptr<CallsHost> callsHost_;
    std::unique_ptr<MatterLeast::PluginApi::WindowVisibilityAccessingHost> visibilityHost_;
    std::unique_ptr<QObject> bundledCalls_;
    std::unique_ptr<QTemporaryDir> _verifiedPluginDirectory;
    std::vector<std::unique_ptr<PluginHost>> plugins_;
};

} // namespace Mattermost
