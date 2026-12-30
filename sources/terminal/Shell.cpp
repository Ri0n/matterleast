// SPDX-License-Identifier: MIT
#include "Shell.h"
#include "LayoutEditor.h"
#include "options/MLOptions.h"
#include "ConversationBrowser.h"
#include "application/ApplicationRuntime.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/DraftService.h"
#include "backend/types/BackendLoginData.h"
#include <QCoreApplication>
#include <QTextBoundaryFinder>
#include <QTimer>
#include <QUrl>
#include <csignal>
#include <utility>

namespace Mattermost {

Shell::Shell(ApplicationRuntime& app, Terminal& tty)
    : runtime(app), terminal(tty)
{
    terminal.setTheme(MLOptions::instance()->value<QString>("terminal/theme", QStringLiteral("auto")));
    connect(&tty, &Terminal::repaintRequested, this, &Shell::refresh);
    connect(&tty, &Terminal::resized, this, [this] {
        if (browser) browser->cancelRead();
        ++revision;
        refresh();
    });
    connect(&tty, &Terminal::focusChanged, this, [this](bool focus) {
        focused = focus;
        if (browser) browser->cancelRead(true);
        if (!focus) runtime.activity().forgetInput();
        else terminal.redraw();
    });
    connect(&tty, &Terminal::frameWritten, this, [this](quint64 written) {
        if (written != ticket || !browser) return;
        // An earlier paint completion must not cancel a newer, still unbound intent.
        browser->frameWritten(written, !queued && focused && !small()
                              && page == Page::Channels && terminal.foreground());
    }, Qt::QueuedConnection);
    connect(&tty, &Terminal::keyPressed, this, &Shell::key);
    connect(&tty, &Terminal::clicked, this, [this](int x, int y) {
        if (!valid || small() || busy || !retirements.isEmpty() || queued || !terminal.foreground()) return;
        if (page == Page::Channels && browser) {
            ++revision;
            runtime.activity().recordInput();
            browser->cancelRead();
            browser->click(x, y);
        } else if (page == Page::Servers && y >= 2 && y < terminal.size().height() - 4) {
            if (terminal.size().width() >= 100 && terminal.size().height() >= 18
                && x >= qBound(24, terminal.size().width() / 4, 38)) return;
            const int row = qMax(0, selected - terminal.size().height() + 7) + y - 2;
            if (row < rows.size()) { selected = row; key(Key::Enter); }
        }
    });
    connect(&tty, &Terminal::wheel, this, [this](Key direction, int x, int y) {
        if (!valid || small() || busy || !retirements.isEmpty()) return;
        if (page == Page::Channels && browser) {
            runtime.activity().recordInput();
            browser->wheel(direction, x, y);
        } else if (page == Page::Servers || page == Page::Layout || page == Page::Help) {
            key(direction == Key::WheelUp ? Key::Up : Key::Down);
        }
    });
    connect(&tty, &Terminal::textEntered, this, [this](const QString& s) { text(s, false); });
    connect(&tty, &Terminal::pasteStarted, this, [this] { pasteRevision = revision; });
    connect(&tty, &Terminal::pasted, this, [this](const QString& s) {
        if (pasteRevision == revision) text(s, true);
        else notice(tr("Paste cancelled: input changed"));
    });
    connect(&tty, &Terminal::pasteRejected, this, [this] { notice(tr("Paste too large")); });
    connect(&tty, &Terminal::controlPressed, this, [this](const QString& c) {
        if (c == "l") return terminal.redraw();
        if (c == "c") key(Key::Quit);
        if (c == "z") ::raise(SIGTSTP);
        if (c == "k") key(Key::Switcher);
        if (c == "g") key(Key::Search);
        if (page == Page::Channels || page == Page::Servers) {
            if (c == "n") key(Key::Down);
            if (c == "p") key(Key::Up);
            if (c == "d") key(Key::Later);
            if (c == "u") key(Key::Earlier);
        }
        if (c == "s") key(Key::Submit);
    });
}

bool Shell::start()
{
    auto& manager = runtime.accounts();
    if (!manager.registerRetirementParticipant(*this)) return false;
    connect(&manager, &AccountManager::sessionRetirementRequested, this, [this](Account* a, Backend* b) {
        const bool lostChat = browser && browser->retire(a);
        if (lostChat && page == Page::Channels && a->state() == AccountConnectionState::AuthenticationRequired) {
            ++revision;
            awaitingStorage.clear();
            message.clear();
            page = Page::Servers;
            rebuild();
            for (int i = 0; i < rows.size(); ++i) {
                if (rows[i].account == a->id() && rows[i].view == runtime.accounts().activeViewId()) {
                    selected = i;
                    break;
                }
            }
        }
        retirements.append(Retirement{a, b});
        unsavedSessions.remove(a->id());
        if (confirmationTarget == b) {
            page = Page::Servers;
            confirmationTarget.clear();
        }
        QTimer::singleShot(0, this, &Shell::finishRetirements);
    });
    connect(&manager, &AccountManager::layoutChanged, this, &Shell::rebuild);
    connect(&manager, &AccountManager::activeViewChanged, this, &Shell::rebuild);
    connect(&manager, &AccountManager::accountConnected, this, &Shell::rebuild);
    connect(&manager, &AccountManager::accountConnected, this, [this] {
        openRestoredWorkspace();
        terminal.redraw();
    }, Qt::QueuedConnection);
    connect(&manager, &AccountManager::tokenStorageFailed, this, [this](Account* item, Backend*) {
        unsavedSessions.insert(item->id());
        if (awaitingStorage == item->id() && page == Page::Servers) {
            awaitingStorage.clear();
            notice(tr("Signed in. Keyring unavailable"));
        } else {
            refresh();
        }
    });
    connect(&manager, &AccountManager::credentialsStored, this,
            [this](const QString& server, const QString& login) {
        if (awaitingStorage.isEmpty() || page != Page::Servers) return;
        const auto* account = runtime.accounts().account(awaitingStorage);
        const auto* record = account ? account->record() : nullptr;
        if (record && record->serverBaseUrl == server && record->loginName == login) {
            awaitingStorage.clear();
            notice(tr("Signed in. Credentials saved"));
        }
    });
    auto* tree = manager.workspaceTreeModel();
    connect(tree, &QAbstractItemModel::dataChanged, this, &Shell::rebuild);
    connect(tree, &QAbstractItemModel::rowsInserted, this, &Shell::rebuild);
    connect(tree, &QAbstractItemModel::rowsRemoved, this, &Shell::rebuild);
    connect(tree, &QAbstractItemModel::modelReset, this, &Shell::rebuild);
    auto& startup = runtime.startup();
    connect(&startup, &ApplicationStartup::catalogLoaded, this, [this](bool ok) {
        valid = ok;
        if (ok) { rebuild(); QTimer::singleShot(0, this, &Shell::openRestoredWorkspace); }
        else notice(tr("Cannot load account catalog"));
    });
    connect(&startup, &ApplicationStartup::cachedSidebarReady, this, [this] {
        if (initialScreen && page == Page::Servers && !busy && valid)
            openChannels();
    });
    connect(&startup, &ApplicationStartup::migrationFailed, this, [this](ApplicationStartup::MigrationError e) {
        valid = false;
        notice(e == ApplicationStartup::MigrationError::UnsupportedVersion
                   ? tr("Newer profile version") : tr("Migration unavailable"));
    });
    connect(&startup, &ApplicationStartup::firstAccountRequired, this, [this] { edit({}); });
    startup.start();
    refresh();
    return true;
}

void Shell::finishRetirements()
{
    const auto pending = std::exchange(retirements, {});
    for (const auto& pair : pending) {
        if (pair.owner && pair.backend && pair.owner->backend() == pair.backend)
            runtime.accounts().finishSessionRetirement(pair.owner, pair.backend);
    }
    rebuild();
}

Shell::~Shell()
{
    cancel();
    finishRetirements();
    if (valid) runtime.accounts().persistViewSessions();
}

void Shell::notice(const QString& value)
{
    message = value;
    refresh();
}

void Shell::refresh()
{
    if (queued) return;
    queued = true;
    QTimer::singleShot(0, this, [this] {
        queued = false;
        if (terminal.size().isValid()) paint();
    });
}

void Shell::edit(const QString& id)
{
    auto* item = runtime.accounts().account(id);
    if (!id.isEmpty() && (!item || !item->record() || item->backend()
        || (item->loginInProgress() && !item->readingSavedToken())))
        return notice(tr("Disconnect before signing in again"));
    awaitingStorage.clear();
    editingId = id;
    fields[0] = item ? item->record()->serverBaseUrl : QString();
    fields[1] = item ? item->record()->loginName : QString();
    fields[2].clear();
    field = fields[0].isEmpty() ? 0 : 2;
    token = false;
    page = Page::Login;
    ++revision;
    notice({});
}

void Shell::cancel()
{
    layoutEditor.reset();
    browser.reset();
    ++generation;
    ++revision;
    fields[2].clear();
    busy = false;
    auto target = attempt;
    attempt.clear();
    if (target) target->cancelLogin();
    if (target && editingId.isEmpty()) runtime.accounts().discardUnconfiguredAccount(target);
    newTitle.clear();
    renameTarget = {};
    editingId.clear();
    confirmationTarget.clear();
    page = Page::Servers;
    notice({});
}

void Shell::submit(bool allowHttp)
{
    if (busy || !valid) return;
    page = Page::Login;
    BackendLoginData data;
    data.domain = fields[0].trimmed();
    if (!data.domain.contains("://")) data.domain.prepend("https://");
    data.username = fields[1].trimmed();
    if (token) data.token = fields[2].trimmed();
    else data.password = fields[2];
    const QUrl url(data.domain, QUrl::StrictMode);
    const auto error = Account::validateCredentials(data);
    if (!url.isValid() || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()
        || error == Account::CredentialError::InvalidServer)
        return notice(tr("Enter a valid server URL"));
    if (error != Account::CredentialError::None) return notice(tr("Login and secret required"));
    if (url.scheme() == "http" && !allowHttp) {
        page = Page::ConfirmHttp;
        return notice(tr("HTTP sends credentials unencrypted"));
    }

    auto& manager = runtime.accounts();
    runtime.startup().cancelMigration();
    auto* item = editingId.isEmpty() ? manager.createAccount() : manager.beginAccountEdit(editingId);
    if (!item || item->backend() || (item->loginInProgress() && !item->readingSavedToken()))
        return notice(tr("Account unavailable"));
    busy = true;
    attempt = item;
    notice(tr("Signing in... Esc cancels"));
    const auto serial = ++generation;
    const QPointer<Shell> self(this);
    const QPointer<Account> owner(item);
    item->login(data, {}, [self, owner, serial](bool ok, const QString&) {
        if (!self || !owner || serial != self->generation || self->attempt != owner) return;
        self->attempt.clear();
        self->busy = false;
        auto& accounts = self->runtime.accounts();
        const auto id = owner->id();
        if (!ok) {
            const auto message = owner->lastLoginFailure().summary;
            if (!owner->record()) {
                accounts.discardUnconfiguredAccount(owner);
            } else if (self->editingId.isEmpty()) {
                // Esc should return to the new record, even on a duplicate.
                self->editingId = id;
                for (int i = 0; i < self->rows.size(); ++i)
                    if (self->rows[i].account == id) self->selected = i;
            }
            self->field = 2;
            return self->notice(message.isEmpty() ? tr("Sign-in failed. Check server and login") : message);
        }
        self->cancel();
        if (!accounts.selectAccount(id)) return self->notice(tr("Cannot select account"));
        self->rebuild();
        for (int i = 0; i < self->rows.size(); ++i)
            if (self->rows[i].account == id && self->rows[i].view == accounts.activeViewId())
                self->selected = i;
        self->awaitingStorage = id;
        self->notice(tr("Signed in. Keyring save not verified"));
    });
}

void Shell::openChannels()
{
    initialScreen = false;
    browser = std::make_unique<ConversationBrowser>(runtime.accounts(), terminal);
    connect(browser.get(), &ConversationBrowser::showServers, this, [this] { key(Key::Servers); }, Qt::QueuedConnection);
    connect(browser.get(), &ConversationBrowser::showLayout, this, &Shell::openLayout);
    connect(browser.get(), &ConversationBrowser::changed, this, &Shell::refresh);
    page = Page::Channels;
    refresh();
}

void Shell::openLayout()
{
    const auto& layout = runtime.accounts().layout();
    if (!layout.validate()) return notice(tr("Add a server first"));
    if (browser) {
        if (!browser->flush()) return;
        browser->cancelRead(true);
    }
    const auto row = browser ? Row{} : rows.value(selected);
    layoutEditor = std::make_unique<LayoutEditor>(layout, row.profile, row.view,
        browser ? runtime.accounts().selectedAccountId() : row.account);
    ++revision;
    page = Page::Layout;
    notice({});
}

void Shell::openRestoredWorkspace()
{
    if (!initialScreen || page != Page::Servers || busy || !valid) return;
    const auto& manager = runtime.accounts();
    const auto* view = manager.viewSession(manager.activeViewId());
    if (!view) return;
    for (const auto& entry : manager.layout().views) {
        if (entry.id != manager.activeViewId()) continue;
        for (const auto& id : entry.accountIds) {
            auto* owner = manager.account(id);
            if (owner && owner->state() == AccountConnectionState::Connected) return openChannels();
        }
    }
}

void Shell::saveTitle()
{
    const auto title = newTitle.trimmed();
    if (title.isEmpty()) return notice(tr("Enter a name"));
    auto& manager = runtime.accounts();
    auto layout = manager.layout();
    const auto rename = [&](auto& records, const QString& id) {
        for (auto& record : records) {
            if (record.id != id) continue;
            if (record.name != renameTarget.title) return false;
            record.name = title;
            return true;
        }
        return false;
    };
    const bool found = !renameTarget.account.isEmpty() ? rename(layout.accounts, renameTarget.account)
        : !renameTarget.view.isEmpty() ? rename(layout.views, renameTarget.view)
        : rename(layout.profiles, renameTarget.profile);
    if (!found) return notice(tr("Selection changed. Cancel and try again"));
    if (!manager.applyLayoutEdits(layout)) return notice(tr("Cannot rename"));
    cancel();
    notice(tr("Renamed"));
}

void Shell::text(const QString& value, bool paste)
{
    initialScreen = false;
    if (browser) browser->cancelRead();
    runtime.activity().recordInput();
    if (!valid || busy || small() || !retirements.isEmpty()) return;
    awaitingStorage.clear();
    ++revision;
    if (page == Page::Layout) {
        layoutEditor->text(value, paste);
        return notice({});
    }
    if (page == Page::Channels) return browser->text(value, paste);
    if (page == Page::Rename) {
        if (value.contains('\n') || value.contains('\r') || newTitle.size() + value.size() > 128)
            return notice(tr("Use one line, up to 128 characters"));
        newTitle += value;
        return notice({});
    }
    if (page == Page::Login) {
        if (fields[field].size() + value.size() > 8192 || value.contains('\n') || value.contains('\r'))
            return notice(tr("Use a single line, up to 8192 characters"));
        if (field != 2) fields[2].clear();
        fields[field] += value;
        return notice({});
    }
    if (paste) return;
    if (page == Page::Help) {
        if (value == "j") key(Key::Down);
        if (value == "k") key(Key::Up);
        return;
    }
    if (page == Page::ConfirmHttp && value == "y") return submit(true);
    if (page == Page::ConfirmRemove) {
        if (value == "n") return cancel();
        if (value != "y" || queued) return;
        const auto id = editingId;
        cancel();
        if (!runtime.accounts().removeAccount(id)) return notice(tr("Cannot remove account"));
        unsavedSessions.remove(id);
        return;
    }
    if (page == Page::ConfirmLocal) {
        if (value == "n") return cancel();
        if (value != "y" || queued) return;
        auto target = confirmationTarget;
        cancel();
        auto* item = target ? runtime.accounts().accountForBackend(target.data()) : nullptr;
        if (!item || item->backend() != target.data() || !unsavedSessions.contains(item->id()))
            return notice(tr("Session unavailable"));
        if (!item->rememberSessionLocally()) return notice(tr("Could not save session locally"));
        unsavedSessions.remove(item->id());
        return notice(tr("Session saved locally"));
    }
    if (page == Page::ConfirmLogout && value == "y") {
        auto target = confirmationTarget;
        cancel();
        if (!target || !runtime.accounts().requestLogout(*target)) notice(tr("Session unavailable"));
        return;
    }
    if (page != Page::Servers) return;
    if (value == "j") return key(Key::Down);
    if (value == "k") return key(Key::Up);
    if (value == "/") return key(Key::Search);
    if (value == "a") return edit({});
    if (value == "L") return openLayout();
    if (rows.isEmpty()) return;
    auto& manager = runtime.accounts();
    if (value == "r") {
        renameTarget = rows[selected];
        newTitle.clear();
        page = Page::Rename;
        return notice({});
    }
    const auto id = rows[selected].account;
    if (id.isEmpty()) return notice(tr("Choose a server first"));
    auto* item = manager.account(id);
    if (!item) return;
    if (value == "x") {
        if (item->backend() || item->loginInProgress())
            return notice(tr("Disconnect before removing this account"));
        editingId = id;
        page = Page::ConfirmRemove;
        return notice({});
    }
    if (value == "e") {
        if (item->record() && item->record()->hasConnectionIdentity()
            && !manager.layout().activeProfileAccountIds().contains(id))
            return notice(tr("Activate this view first"));
        return edit(id);
    }
    if (value == "c") {
        if (item->backend() || item->loginInProgress()) return notice(tr("Already connected or connecting"));
        if (!item->record() || !item->record()->hasConnectionIdentity()) return edit(id);
        if (!manager.layout().activeProfileAccountIds().contains(id))
            return notice(tr("Activate this view first"));
        manager.restoreAccount(id);
    }
    if (value == "d") {
        if (!item->backend() && !item->loginInProgress() && item->state() != AccountConnectionState::Unavailable)
            return notice(tr("Already disconnected"));
        if (!manager.disconnectAccount(id)) return notice(tr("Cannot disconnect"));
        return notice(tr("Disconnected"));
    }
    if (value == "s" && item->backend() && unsavedSessions.contains(id)) {
        confirmationTarget = item->backend();
        page = Page::ConfirmLocal;
        return notice({});
    }
    if (value == "l") {
        if (!item->backend()) return notice(tr("No connected session"));
        confirmationTarget = item->backend();
        page = Page::ConfirmLogout;
        notice(tr("Sign out of the selected account?"));
    }
}

void Shell::flushDraft()
{
    if (browser) browser->flush();
}

void Shell::suspend()
{
    if (browser) browser->cancelRead(true);
    flushDraft();
}

void Shell::key(Key input)
{
    initialScreen = false;
    if (browser) browser->cancelRead();
    runtime.activity().recordInput();
    ++revision;
    if (input == Key::Quit) {
        if (browser && !browser->flush()) return;
        if (!quitRevision || quitRevision + 1 != revision) {
            for (auto* account : runtime.accounts().allAccounts()) {
                auto& drafts = account->drafts();
                if (drafts.localState() == DraftService::LocalState::Saved || !drafts.draftCount()) continue;
                quitRevision = revision;
                const auto warning = tr("Unsaved local drafts! F10 again to quit");
                if (browser) return browser->warn(warning);
                return notice(warning);
            }
        }
        return QCoreApplication::quit();
    }
    if (!valid) return;
    if ((page == Page::ConfirmLocal || page == Page::ConfirmRemove) && input == Key::Enter) return cancel();
    awaitingStorage.clear();
    if (page == Page::Layout) {
        if ((small() || busy || !retirements.isEmpty()) && input != Key::Escape) return;
        const auto result = layoutEditor->key(input, terminal.size().height());
        if (result == LayoutEditor::Result::Continue) return notice({});
        if (result == LayoutEditor::Result::Save) {
            const auto& draft = layoutEditor->draft();
            QString error;
            if (!draft.validateEdit(&error) || !runtime.accounts().applyLayoutEdits(draft, &error))
                return notice(error.isEmpty() ? tr("Cannot save layout") : error);
        }
        layoutEditor.reset();
        page = browser ? Page::Channels : Page::Servers;
        if (browser && result == LayoutEditor::Result::Save) browser->warn(tr("Layout saved"));
        return notice(result == LayoutEditor::Result::Save ? tr("Layout saved") : QString());
    }
    if (input == Key::Escape) {
        if (page == Page::Channels && browser->back()) return;
        if (page == Page::Help) page = previous;
        else if (page == Page::ConfirmHttp) page = Page::Login;
        else return cancel();
        return notice({});
    }
    if (small() || busy || !retirements.isEmpty()) return;
    if (page == Page::Rename) {
        if (input == Key::Enter) return saveTitle();
        if (input == Key::Backspace) {
            QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, newTitle);
            finder.toEnd();
            const auto start = finder.toPreviousBoundary();
            if (start >= 0) newTitle.truncate(start);
        }
        return notice({});
    }
    if (input == Key::Servers) {
        if (browser && !browser->flush()) return;
        return cancel();
    }
    if ((input == Key::Channels || input == Key::Switcher || input == Key::Search || input == Key::NextUnread) && page == Page::Servers) {
        openChannels();
        if (input != Key::Channels) browser->key(input);
        return refresh();
    }
    if (page == Page::Channels) return browser->key(input);
    if (page == Page::Help) {
        if (input == Key::Help) page = previous;
        else shortcuts.move(input, terminal.size().height());
        return refresh();
    }
    if (input == Key::Help && (page == Page::Servers || page == Page::Login)) {
        previous = page;
        shortcuts.reset();
        page = Page::Help;
        return refresh();
    }
    if (page == Page::Login) {
        if (input == Key::Submit || (input == Key::Enter && field == 2)) return submit();
        if (input == Key::Tab || input == Key::Down || input == Key::Enter)
            field = (field + 1) % 3;
        if (input == Key::Up) field = (field + 2) % 3;
        if (input == Key::Left || input == Key::Right) {
            token = !token;
            fields[2].clear();
        }
        if (input == Key::Backspace) {
            QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, fields[field]);
            finder.toEnd();
            const auto pos = finder.toPreviousBoundary();
            if (pos >= 0) {
                if (field != 2) fields[2].clear();
                fields[field].truncate(pos);
            }
        }
        return notice({});
    }
    if (page != Page::Servers || rows.isEmpty()) return;
    if (input == Key::Down && selected + 1 < rows.size()) ++selected;
    if (input == Key::Up && selected > 0) --selected;
    if (input == Key::Enter) {
        const auto row = rows[selected];
        if (row.view.isEmpty()) return notice(tr("Choose a view or account"));
        if (!runtime.accounts().activateView(row.view, row.account))
            return notice(tr("Cannot activate this view"));
        return openChannels();
    }
    notice({});
}
} // namespace Mattermost
