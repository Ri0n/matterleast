// SPDX-License-Identifier: MIT
#include "Shell.h"
#include "LayoutEditor.h"
#include "ConversationBrowser.h"
#include "application/ApplicationRuntime.h"
#include "backend/Account.h"
#include "backend/Backend.h"

namespace Mattermost {

void Shell::appendRows(const QModelIndex& parent, int depth)
{
    auto* tree = runtime.accounts().workspaceTreeModel();
    using Model = WorkspaceTreeModel;
    for (int i = 0; i < tree->rowCount(parent); ++i) {
        const auto index = tree->index(i, 0, parent);
        rows.append(Row{index.data().toString(), index.data(Model::AccountIdRole).toString(),
                        index.data(Model::ViewIdRole).toString(), index.data(Model::ProfileIdRole).toString(),
                        index.data(Model::StatusRole).toString(),
                        depth, index.data(Model::ActiveRole).toBool()});
        appendRows(index, depth + 1);
    }
}

void Shell::rebuild()
{
    const auto old = rows.value(selected);
    rows.clear();
    appendRows({}, 0);
    selected = 0;
    for (int i = 0; i < rows.size(); ++i) {
        if (!old.title.isEmpty() && rows[i].account == old.account && rows[i].view == old.view
            && rows[i].profile == old.profile) {
            selected = i;
            break;
        }
        if (rows[i].account == runtime.accounts().selectedAccountId()
            && rows[i].view == runtime.accounts().activeViewId()) selected = i;
    }
    refresh();
}

bool Shell::small() const
{
    return terminal.size().width() < 40 || terminal.size().height() < 10;
}

void Shell::paint()
{
    // Let the terminal emulator paste the primary selection into the focused login field.
    terminal.setMouseCapture(page != Page::Login);
    using Style = Terminal::Style;
    Terminal::Frame frame;
    const int w = terminal.size().width(), h = terminal.size().height();
    if (small()) {
        terminal.present({{0, 0, w, tr("Resize to 40x10 | F10 quit"), Style::Warning}}, ++ticket);
        return;
    }
    if (page == Page::Layout) {
        layoutEditor->paint(frame, terminal.size(), message);
        terminal.present(std::move(frame), ++ticket);
        return;
    }
    if (page == Page::Channels) {
        browser->paint(frame, ++ticket);
        terminal.present(std::move(frame), ticket);
        return;
    }
    const bool wide = w >= 100 && h >= 18 && (!rows.isEmpty() || page == Page::Servers);
    const int side = wide ? qBound(24, w / 4, 38) : 0;
    const int x = page == Page::Login ? side + qMax(1, (w - side - 58) / 2) : wide ? side + 2 : 1;
    auto line = [&](int y, const QString& s, Style style = Style::Normal) {
        frame.append({x, y, w - x - 1, s, style});
    };
    const int brand = wide ? side : 14;
    frame.append({0, 0, brand, " MatterLeast", Style::Brand});
    frame.append({brand, 0, w - brand, "  " + tr("Servers"), Style::Title});
    QString hints = tr(" F3 Channels  a Add  F1 Help  F10 Quit");
    if (wide || page == Page::Servers) {
        const int width = wide ? side : w;
        const int count = h - 6;
        const int start = qMax(0, selected - count + 1);
        if (rows.isEmpty() && valid) frame.append({1, 2, width - 1, tr("No accounts")});
        for (int i = start; i < rows.size() && i < start + count; ++i) {
            const auto& row = rows[i];
            const auto label = QString(row.depth * 2, ' ') + (i == selected ? "› " : "  ")
                + (row.active ? "● " : "") + row.title;
            frame.append({0, 2 + i - start, width, label, i == selected ? Style::Selected : Style::Normal});
        }
        if (wide)
            for (int y = 1; y < h - 2; ++y) frame.append({side, y, 1, QStringLiteral("│"), Style::Divider});
    }
    if (!valid) {
        hints = tr(" F10 Quit");
    } else if (page == Page::Rename) {
        line(2, tr("Rename"), Style::Accent);
        line(3, renameTarget.title, Style::Muted);
        frame.append({x, 5, w - x - 1, newTitle + QChar(0x258f), Style::Active, true});
        hints = tr(" Enter Save   Esc Cancel");
    } else if (page == Page::Login) {
        const bool roomy = h >= 16;
        const int top = roomy ? (h - 11) / 2 : 1;
        line(top, editingId.isEmpty() ? tr("Add account") : tr("Sign in again"), Style::Accent);
        const QString labels[] = {tr("Server"), tr("Login"), token ? tr("Token") : tr("Password")};
        for (int i = 0; i < 3; ++i) {
            const bool current = i == field;
            const int y = top + 2 + i * (roomy ? 2 : 1);
            line(y, (current ? "› " : "  ") + labels[i], current ? Style::Accent : Style::Normal);
            QString shown = i == 2 && !fields[i].isEmpty() ? QStringLiteral("********") : fields[i];
            if (current && !busy) shown += QChar(0x258f);
            frame.append({x + 12, y, qMin(44, w - x - 13), " " + shown, current ? Style::Active : Style::Title, true});
        }
        line(top + (roomy ? 8 : 5), tr("Left/Right: password or token"), Style::Muted);
        hints = tr(" Tab Next  F4 Sign in  Esc Back  F10 Quit");
    } else if (page == Page::Help) {
        frame.clear();
        shortcuts.paint(frame, terminal.size(), true);
        return terminal.present(std::move(frame), ++ticket);
    } else if (page == Page::ConfirmLocal || page == Page::ConfirmRemove) {
        const bool remove = page == Page::ConfirmRemove;
        const auto* item = remove ? runtime.accounts().account(editingId)
                                  : runtime.accounts().accountForBackend(confirmationTarget.data());
        const auto* saved = item ? item->record() : nullptr;
        line(1, remove ? tr("Remove this account?") : tr("Remember session on this host?"), Style::Accent);
        if (saved) {
            line(2, saved->serverBaseUrl);
            line(3, saved->loginName);
        }
        if (remove) {
            if (saved) line(4, saved->name);
            hints = tr(" y Remove   Enter/Esc No");
        } else {
            line(5, tr("Anyone with the profile files and"), Style::Warning);
            line(6, tr("host ID can recover the token."), Style::Warning);
            hints = tr(" y Save   Enter/Esc No");
        }
    } else if (page == Page::ConfirmHttp || page == Page::ConfirmLogout) {
        line(2, page == Page::ConfirmHttp ? fields[0] : rows.value(selected).title, Style::Warning);
        line(4, tr("Press y to confirm or Esc to cancel"));
        hints = tr(" Esc Cancel");
    } else if (!rows.isEmpty()) {
        const auto row = rows[selected];
        auto* item = runtime.accounts().account(row.account);
        if (wide) {
            line(2, row.title, Style::Accent);
            line(3, tr("Enter or F3   Open channels"), Style::Normal);
        }
        hints = tr(" Enter Open  F3 Channels  L Layout  r Rename  a Add  F1 Help  F10 Quit");
        if (item && item->record()) {
            line(wide ? 4 : h - 4, item->record()->serverBaseUrl);
            line(wide ? 5 : h - 3, item->record()->loginName + "   " + row.status, Style::Accent);
            if (item->backend() && unsavedSessions.contains(row.account))
                hints = tr(" s Remember session   Enter Open  F3 Channels");
            else if (!item->backend() && item->state() == AccountConnectionState::AuthenticationRequired)
                hints = tr(" e Sign in again   x Remove   F3 Channels   L Layout   F10 Quit");
            else if (wide) {
                if (item->backend()) line(8, tr("d Disconnect   l Logout"));
                else if (item->loginInProgress() || item->state() == AccountConnectionState::Unavailable)
                    line(8, tr("d Cancel connection"));
                else line(8, tr("c Connect   e Sign in again   x Remove"));
            }
        }
    } else if (wide) {
        line(2, tr("Press a to add your first account"), Style::Accent);
    }
    frame.append({1, h - 2, w - 2, message, Style::Warning});
    frame.append({0, h - 1, w, hints, Style::Title});
    terminal.present(std::move(frame), ++ticket);
}

} // namespace Mattermost
