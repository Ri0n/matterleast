// SPDX-License-Identifier: MIT
#pragma once
#include "ShortcutHelp.h"
#include "Terminal.h"
#include <QPointer>
#include <QSet>
#include <QModelIndex>

namespace Mattermost {
class ApplicationRuntime;
class Account;
class ConversationBrowser;
class LayoutEditor;
class Backend;

class Shell final : public QObject
{
    Q_OBJECT
public:
    Shell(ApplicationRuntime& runtime, Terminal& terminal);
    ~Shell() override;
    bool start();
    void refresh();
    void flushDraft();
    void suspend();

private:
    using Key = Terminal::Key;
    struct Row {
        QString title, account, view, profile, status;
        int depth;
        bool active;
    };
    struct Retirement { QPointer<Account> owner; QPointer<Backend> backend; };
    enum class Page { Servers, Channels, Layout, Login, Rename, Help, ConfirmHttp, ConfirmLogout, ConfirmRemove, ConfirmLocal };
    void paint();
    void openChannels();
    void openLayout();
    void openRestoredWorkspace();
    void rebuild();
    void appendRows(const QModelIndex& parent, int depth);
    void key(Key input);
    void text(const QString& value, bool paste);
    void edit(const QString& id);
    void submit(bool allowHttp = false);
    void cancel();
    void saveTitle();
    void finishRetirements();
    void notice(const QString& value);
    bool small() const;

    ApplicationRuntime& runtime;
    Terminal& terminal;
    std::unique_ptr<ConversationBrowser> browser;
    std::unique_ptr<LayoutEditor> layoutEditor;
    QVector<Row> rows;
    QVector<Retirement> retirements;
    ShortcutHelp shortcuts;
    int selected = 0;
    Page page = Page::Servers;
    Page previous = Page::Servers;
    QString message;
    QString fields[3];
    QString editingId, awaitingStorage;
    Row renameTarget{};
    QString newTitle;
    QPointer<Account> attempt;
    QPointer<Backend> confirmationTarget;
    QSet<QString> unsavedSessions;
    bool focused = true, initialScreen = true;
    quint64 quitRevision = 0;
    quint64 generation = 0, revision = 0, pasteRevision = 0, ticket = 0;
    int field = 0;
    bool token = false, busy = false, valid = false, queued = false;
};
} // namespace Mattermost
