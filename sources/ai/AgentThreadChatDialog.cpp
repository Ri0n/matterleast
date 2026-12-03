#include "AgentThreadChatDialog.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextBrowser>
#include <QTextCursor>
#include <QVBoxLayout>

#include <utility>

namespace Mattermost {

AgentThreadChatDialog::AgentThreadChatDialog(
    AiThreadMcpServer& server, QString channelId, QString rootId, QWidget* parent)
    : QDialog(parent)
    , _session(server, std::move(channelId), std::move(rootId))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlag(Qt::Window, true);
    setObjectName(QStringLiteral("agentThreadChatDialog"));
    setWindowTitle(tr("AI agent · Thread"));
    resize(640, 580);

    auto* layout = new QVBoxLayout(this);
    _status = new QLabel(this);
    _status->setObjectName(QStringLiteral("agentStatus"));
    _status->setWordWrap(true);
    layout->addWidget(_status);

    _messages = new QTextBrowser(this);
    _messages->setObjectName(QStringLiteral("agentTranscript"));
    _messages->setOpenExternalLinks(false);
    layout->addWidget(_messages, 1);

    _allowPosting = new QCheckBox(
        tr("Allow the agent to post replies in this Mattermost thread"), this);
    _allowPosting->setObjectName(QStringLiteral("agentAllowPosting"));
    _allowPosting->setChecked(false);
    layout->addWidget(_allowPosting);

    _input = new QPlainTextEdit(this);
    _input->setObjectName(QStringLiteral("agentPrompt"));
    _input->setPlaceholderText(tr("Ask the agent about this thread…"));
    _input->setMaximumHeight(110);
    layout->addWidget(_input);

    auto* buttons = new QHBoxLayout;
    _restart = new QPushButton(tr("Reconnect"), this);
    _restart->setObjectName(QStringLiteral("agentReconnect"));
    buttons->addWidget(_restart);
    buttons->addStretch();
    _cancel = new QPushButton(tr("Stop"), this);
    _send = new QPushButton(tr("Send to agent"), this);
    _send->setDefault(true);
    buttons->addWidget(_cancel);
    buttons->addWidget(_send);
    layout->addLayout(buttons);

    connect(_allowPosting, &QCheckBox::toggled, &_session, &AgentThreadSession::setWriteEnabled);
    connect(_send, &QPushButton::clicked, this, &AgentThreadChatDialog::submit);
    connect(_cancel, &QPushButton::clicked, &_session, &AgentThreadSession::cancel);
    connect(_restart, &QPushButton::clicked, &_session, &AgentThreadSession::reconnect);
    connect(&_session, &AgentThreadSession::statusChanged, _status, &QLabel::setText);
    connect(&_session, &AgentThreadSession::controlsChanged, this, &AgentThreadChatDialog::updateControls);
    connect(&_session, &AgentThreadSession::turnStarted, this, &AgentThreadChatDialog::beginTurn);
    connect(&_session, &AgentThreadSession::answerChanged, this, &AgentThreadChatDialog::replaceAssistant);
    connect(&_session, &AgentThreadSession::permissionRequested, this, &AgentThreadChatDialog::requestPermission);
    connect(&_session, &AgentThreadSession::dismissPermissions, this, &AgentThreadChatDialog::closePermissionDialogs);
    connect(&_session, &AgentThreadSession::retired, this, &QDialog::close);
    connect(&_session, &AgentThreadSession::initialized, this, [this] {
        _messages->append(tr("ACP will connect the agent to MatterLeast MCP automatically. "
                             "Posting into the thread is disabled until you allow it."));
    });
    _session.initialize();
    updateControls();
}

AgentThreadChatDialog::~AgentThreadChatDialog()
{
    closePermissionDialogs();
}

void AgentThreadChatDialog::submit()
{
    _session.submit(_input->toPlainText());
}

void AgentThreadChatDialog::beginTurn(const QString& message)
{
    _input->clear();
    QTextCursor cursor(_messages->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral("\nYou:\n") + message
                      + QStringLiteral("\n\nAgent:\n"));
    _assistantStart = cursor.position();
    cursor.insertText(tr("Working…"));
    _messages->setTextCursor(cursor);
    _messages->ensureCursorVisible();
}

void AgentThreadChatDialog::replaceAssistant(const QString& text)
{
    if (_assistantStart < 0)
        return;
    QTextCursor cursor(_messages->document());
    cursor.setPosition(_assistantStart);
    cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    cursor.insertText(text);
    _messages->setTextCursor(cursor);
    _messages->ensureCursorVisible();
}

void AgentThreadChatDialog::requestPermission(
    const QJsonValue& id, const QJsonObject& params)
{
    const QJsonObject tool = params.value(QStringLiteral("toolCall")).toObject();
    const QString title = tool.value(QStringLiteral("title")).toString();
    const QString name = tool.value(QStringLiteral("name")).toString();
    QString details = title.isEmpty() ? tr("Agent requests permission") : title;
    if (!name.isEmpty())
        details += QStringLiteral("\nTool: ") + name;
    const QJsonValue raw = tool.value(QStringLiteral("rawInput"));
    if (!raw.isUndefined() && !raw.isNull()) {
        details += QStringLiteral("\n\n") +
            QString::fromUtf8(QJsonDocument(QJsonArray{raw})
                              .toJson(QJsonDocument::Indented)).left(8000);
    }

    auto* box = new QMessageBox(QMessageBox::Question, tr("Agent permission"),
                                details, QMessageBox::NoButton, this);
    box->setTextFormat(Qt::PlainText);
    box->setAttribute(Qt::WA_DeleteOnClose);
    _permissionDialogs.append(box);
    const QJsonArray options = params.value(QStringLiteral("options")).toArray();
    bool any = false;
    for (const QJsonValue& v : options) {
        const QJsonObject option = v.toObject();
        const QString optionId = option.value(QStringLiteral("optionId")).toString();
        const QString label = option.value(QStringLiteral("name")).toString();
        if (optionId.isEmpty() || label.isEmpty())
            continue;
        auto* button = box->addButton(label, QMessageBox::ActionRole);
        connect(button, &QPushButton::clicked, this,
                [this, id, optionId] { _session.answerPermission(id, optionId); });
        any = true;
    }
    if (!any)
        box->addButton(tr("Cancel"), QMessageBox::RejectRole);
    connect(box, &QDialog::finished, this, [this, id](int) {
        _session.answerPermission(id, QString());
    });
    box->open();
}

void AgentThreadChatDialog::closePermissionDialogs()
{
    const auto dialogs = _permissionDialogs;
    _permissionDialogs.clear();
    for (const auto& dialog : dialogs)
        if (dialog)
            dialog->close();
}

void AgentThreadChatDialog::updateControls()
{
    _send->setEnabled(_session.canSend());
    _cancel->setEnabled(_session.canCancel());
    _allowPosting->setEnabled(_session.available());
    _restart->setEnabled(_session.canReconnect());
}

} // namespace Mattermost
