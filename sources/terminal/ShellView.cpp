// SPDX-License-Identifier: MIT
#include "Shell.h"
#include "ConversationBrowser.h"
#include "application/ApplicationRuntime.h"
#include "backend/Account.h"

namespace Mattermost {

void Shell::appendRows(const QModelIndex& parent, int depth)
{
    auto* tree = runtime.accounts().workspaceTreeModel();
    using Model = WorkspaceTreeModel;
    for (int i = 0; i < tree->rowCount(parent); ++i) {
        const auto index = tree->index(i, 0, parent);
        rows.append(Row{index.data().toString(), index.data(Model::AccountIdRole).toString(),
                        index.data(Model::ViewIdRole).toString(), index.data(Model::StatusRole).toString(),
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
            && rows[i].title == old.title) {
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
    using Style = Terminal::Style;
    Terminal::Frame frame;
    const int w = terminal.size().width(), h = terminal.size().height();
    if (small()) {
        terminal.present({{0, 0, w, tr("Resize to 40x10 | F10 quit"), Style::Warning}}, ++ticket);
        return;
    }
    if (page == Page::Channels) {
        browser->paint(frame, ++ticket);
        terminal.present(std::move(frame), ticket);
        return;
    }
    const bool wide = w >= 100 && h >= 18;
    const int side = wide ? qBound(24, w / 4, 38) : 0;
    const int x = wide ? side + 2 : 1;
    auto line = [&](int y, const QString& s, Style style = Style::Normal) {
        frame.append({x, y, w - x - 1, s, style});
    };
    frame.append({0, 0, w, QStringLiteral(" MatterLeast   /   ") + tr("Servers"), Style::Title});
    QString hints = tr(" F3 Channels  a Add  F1 Help  F10 Quit");
    if (wide || page == Page::Servers) {
        const int width = wide ? side : w;
        const int count = h - 6;
        const int start = qMax(0, selected - count + 1);
        if (rows.isEmpty() && valid) frame.append({1, 2, width - 1, tr("No accounts")});
        for (int i = start; i < rows.size() && i < start + count; ++i) {
            const auto& row = rows[i];
            const auto label = QString(row.depth * 2, ' ') + (i == selected ? "> " : "  ")
                + (row.active ? "* " : "") + row.title;
            frame.append({0, 2 + i - start, width, label, i == selected ? Style::Selected : Style::Normal});
        }
        if (wide)
            for (int y = 1; y < h - 2; ++y) frame.append({side, y, 1, QStringLiteral("│"), Style::Accent});
    }
    if (!valid) {
        hints = tr(" F10 Quit");
    } else if (page == Page::Login) {
        line(1, editingId.isEmpty() ? tr("Add account") : tr("Sign in again"), Style::Accent);
        const QString labels[] = {tr("Server"), tr("Login"), token ? tr("Token") : tr("Password")};
        for (int i = 0; i < 3; ++i) {
            const bool current = i == field;
            line(3 + i, (current ? "> " : "  ") + labels[i], Style::Accent);
            QString shown = i == 2 && !fields[i].isEmpty() ? QStringLiteral("********") : fields[i];
            if (current && !busy) shown += '_';
            frame.append({x + 12, 3 + i, w - x - 13, shown, current ? Style::Selected : Style::Normal, true});
        }
        line(6, tr("Left/Right: password or token"));
        hints = tr(" Tab Next  F4 Sign in  Esc Back  F10 Quit");
    } else if (page == Page::Help) {
        line(1, tr("Keyboard shortcuts"), Style::Accent);
        line(2, tr("F2 Servers  F3 Channels  Ctrl+Z Stop"));
        line(3, tr("Up/Down Select    Enter Activate"));
        line(4, tr("a Add server    e Sign in again"));
        line(5, tr("c Connect    d Disconnect    l Logout"));
        line(6, tr("Tab Next field    Ctrl+S Sign in"));
        hints = tr(" Esc Back");
    } else if (page == Page::ConfirmHttp || page == Page::ConfirmLogout) {
        line(2, page == Page::ConfirmHttp ? fields[0] : rows.value(selected).title, Style::Warning);
        line(4, tr("Press y to confirm or Esc to cancel"));
        hints = tr(" Esc Cancel");
    } else if (!rows.isEmpty()) {
        const auto row = rows[selected];
        auto* item = runtime.accounts().account(row.account);
        if (wide) {
            line(2, row.title, Style::Accent);
            line(3, tr("Enter or F3   Open channels"), Style::Selected);
        }
        hints = tr(" Enter Channels  F3 Channels  a Add  F1 Help  F10 Quit");
        if (item && item->record()) {
            line(wide ? 4 : h - 4, item->record()->serverBaseUrl);
            line(wide ? 5 : h - 3, item->record()->loginName + "   " + row.status, Style::Accent);
            if (wide) line(8, tr("c Connect   d Disconnect   e Sign in again   l Logout"));
        }
    } else if (wide) {
        line(2, tr("Press a to add your first account"), Style::Accent);
    }
    frame.append({1, h - 2, w - 2, message, Style::Warning});
    frame.append({0, h - 1, w, hints, Style::Title});
    terminal.present(std::move(frame), ++ticket);
}

} // namespace Mattermost
