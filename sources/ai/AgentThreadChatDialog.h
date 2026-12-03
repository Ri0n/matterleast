#pragma once

#include <QDialog>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QPointer>
#include <QString>
#include "AgentThreadSession.h"

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTextBrowser;
class QMessageBox;

namespace Mattermost {
class AiThreadMcpServer;

class AgentThreadChatDialog final : public QDialog
{
    Q_OBJECT
public:
    AgentThreadChatDialog(AiThreadMcpServer& server, QString channelId,
                          QString rootId, QWidget* parent = nullptr);
    ~AgentThreadChatDialog() override;

private:
    void submit();
    void beginTurn(const QString& message);
    void replaceAssistant(const QString& text);
    void requestPermission(const QJsonValue& id, const QJsonObject& params);
    void closePermissionDialogs();
    void updateControls();

    AgentThreadSession _session;
    QTextBrowser* _messages = nullptr;
    QPlainTextEdit* _input = nullptr;
    QLabel* _status = nullptr;
    QCheckBox* _allowPosting = nullptr;
    QPushButton* _send = nullptr;
    QPushButton* _cancel = nullptr;
    QPushButton* _restart = nullptr;
    QList<QPointer<QMessageBox>> _permissionDialogs;
    int _assistantStart = -1;
};

} // namespace Mattermost
