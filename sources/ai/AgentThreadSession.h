#pragma once

#include <QPointer>
#include "AcpClient.h"

namespace Mattermost {

class AiThreadMcpServer;

// Owns one thread-scoped capability and its ACP process, independently of
// any transcript widget. The frontend supplies explicit permission decisions.
class AgentThreadSession final : public QObject {
    Q_OBJECT
public:
    AgentThreadSession(AiThreadMcpServer& server, QString channelId,
                       QString rootId, QObject* parent = nullptr);
    ~AgentThreadSession() override;
    void initialize();
    void reconnect();
    bool submit(const QString& message);
    void cancel();
    void setWriteEnabled(bool enabled);
    void answerPermission(const QJsonValue& id, const QString& optionId);

    bool available() const;
    bool canSend() const;
    bool canCancel() const;
    bool canReconnect() const;

signals:
    void initialized();
    void statusChanged(const QString& status);
    void controlsChanged();
    void turnStarted(const QString& message);
    void answerChanged(const QString& text);
    void permissionRequested(const QJsonValue& id, const QJsonObject& params);
    void dismissPermissions();
    void retired();

private:
    QString executablePath() const;
    void startAgent(bool restoreSession);
    QString initialPrompt(const QString& message) const;
    void appendAssistantChunk(const QString& text);
    void finishTurn(const QString& reason);
    void revoke();
    QPointer<AiThreadMcpServer> _server;
    const QString _channelId;
    const QString _rootId;
    QString _token;
    QString _savedSessionId;
    AcpClient _client;
    QString _streamedText;
    bool _initialized = false;
    bool _running = false;
    bool _firstTurn = true;
    bool _cancelling = false;
};

} // namespace Mattermost
