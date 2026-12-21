// SPDX-License-Identifier: MIT
#pragma once
#include "Terminal.h"
#include "application/ComposerDraftSession.h"
#include <QTimer>

namespace Mattermost {
class Account;
class AccountManager;

class Composer final : public QObject
{
    Q_OBJECT
public:
    Composer(AccountManager& manager, Account& account, const QString& channel,
             const QString& root, bool recovered);
    void insert(const QString& value);
    void key(Terminal::Key input);
    bool flush();
    void paint(Terminal& terminal, Terminal::Frame& frame, int x, int width, int height);
    bool conflicted() const { return conflict; }
signals:
    void changed();
    void queued();
private:
    void reload();
    void reconcile();
    bool save();
    void send();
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
