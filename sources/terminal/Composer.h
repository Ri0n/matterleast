// SPDX-License-Identifier: MIT
#pragma once
#include "Terminal.h"
#include "application/ComposerDraftSession.h"
#include <QTimer>
#include <atomic>
#include <memory>

namespace Mattermost {
class BackendPost;
class ComposerAutocomplete;
class Account;
class AccountManager;

class Composer final : public QObject
{
    Q_OBJECT
public:
    Composer(AccountManager& manager, Account& account, const QString& channel,
             const QString& root, bool recovered);
    ~Composer() override;
    void insert(const QString& value, bool paste = false);
    void selectDraft(const QString& key);
    void quote(const QString& key);
    void beginEdit(const BackendPost& post);
    void attach(const QString& path, bool pasted = false);
    void key(Terminal::Key input);
    bool flush();
    void paint(Terminal& terminal, Terminal::Frame& frame, int x, int width, int height, int bottom);
signals:
    void changed();
    void queued();
    void editApplied();
private:
    void reload();
    void reconcile();
    bool save(bool keepMine = false);
    void send();
    void complete();
    void sendEdit(BackendChannel& channel);
    ComposerAutocomplete* completion = nullptr;
    QString trigger, editId, original;
    QList<QString> editFiles;
    int suggestion = 0;
    void moveLine(bool up);
    int completionStart = 0, completionEnd = 0;
    std::shared_ptr<std::atomic_bool> importing;
    std::shared_ptr<std::atomic_int> importPercent;
    QTimer importRefresh;
    void nextDraft();
    AccountManager& manager;
    QPointer<Account> owner;
    ComposerDraftSession session;
    QTimer timer;
    DraftEntry base, remote;
    QString buffer, error;
    int cursor = 0;
    quint64 revision = 0;
    bool edited = false, conflict = false, busy = false;
};
} // namespace Mattermost
