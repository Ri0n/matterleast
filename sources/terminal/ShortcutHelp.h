// SPDX-License-Identifier: MIT
#pragma once
#include "Terminal.h"
#include <QCoreApplication>
#include <limits>

namespace Mattermost {
class ShortcutHelp {
    Q_DECLARE_TR_FUNCTIONS(Mattermost::ShortcutHelp)
    int offset = 0;
    struct Row { QString keys, action; };
public:
    void reset() { offset = 0; }

    void move(Terminal::Key key, int height)
    {
        using Key = Terminal::Key;
        const int page = qMax(1, height - 3);
        if (key == Key::Up) --offset;
        if (key == Key::Down) ++offset;
        if (key == Key::Earlier) offset -= page;
        if (key == Key::Later) offset += page;
        if (key == Key::Home) offset = 0;
        if (key == Key::End) offset = std::numeric_limits<int>::max();
    }

private:
    static QVector<Row> rowsFor(bool servers)
    {
        if (servers) {
            return {
                {"", tr("Servers")},
                {"j / k", tr("Down / up")},
                {"Enter", tr("Open channels")},
                {"a", tr("Add server")},
                {"L", tr("Server layout")},
                {"r", tr("Rename")},
                {"e", tr("Sign in again")},
                {"c", tr("Connect")},
                {"d", tr("Disconnect")},
                {"l", tr("Log out")},
                {"x", tr("Remove account")},
                {"s", tr("Remember session without keyring")},
                {"", tr("Sign in")},
                {"Tab", tr("Next field")},
                {"F4  Ctrl+S", tr("Sign in")},
                {"Esc", tr("Back")},
                {"Ctrl+L", tr("Redraw")},
                {"Ctrl+Z", tr("Suspend")},
                {"F10", tr("Quit")}
            };
        }
        return {
            {"", tr("Channels")},
            {"j / k", tr("Down / up")},
            {"h / l", tr("Fold / open")},
            {"/  Ctrl+K  Ctrl+G", tr("Find channel")},
            {"f  Alt+F", tr("Letter hints")},
            {"n  Alt+N  Alt+A", tr("Next unread")},
            {"a / A", tr("Activity / attention")},
            {"F7 / F8", tr("Back / forward")},
            {"", tr("Messages")},
            {"j / k", tr("Next / previous")},
            {"gg / G", tr("Top / end")},
            {"PgUp / PgDn", tr("Scroll by page")},
            {"Ctrl+U / Ctrl+D", tr("Page up / down")},
            {"t  Enter", tr("Open thread")},
            {"u", tr("First unread")},
            {"m", tr("Read visible")},
            {"", tr("Writing")},
            {"i", tr("Write message")},
            {"q", tr("Quote")},
            {"s", tr("Toggle saved")},
            {"F", tr("Toggle follow")},
            {"D", tr("Recovered drafts")},
            {"r", tr("Retry sending")},
            {"x", tr("Cancel sending")},
            {"", tr("Workspace")},
            {":", tr("Commands")},
            {":layout", tr("Server layout")},
            {"F2 / F3", tr("Servers / channels")},
            {"Backspace", tr("Leave thread")},
            {"Ctrl+L", tr("Redraw")},
            {"Ctrl+Z", tr("Suspend")},
            {"Esc", tr("Back")},
            {"F10", tr("Quit")}
        };
    }

public:
    void paint(Terminal::Frame& frame, QSize size, bool servers)
    {
        using Style = Terminal::Style;
        const auto rows = rowsFor(servers);
        const int w = size.width(), h = size.height();
        const int columns = w >= 88 ? 2 : 1;
        const int width = w / columns;
        const int groups = servers ? 2 : 4;
        const int stride = servers ? 10 : 9;
        const int total = groups / columns * stride - (servers && columns == 1 ? 3 : 1);
        const int limit = qMax(0, total - (h - 2));
        offset = qBound(0, offset, limit);
        const auto title = servers ? tr("Keyboard shortcuts") : tr("Navigation shortcuts");
        frame.append({0, 0, w, " " + title, Style::Title});
        int group = -1, line = 0;
        for (const auto& row : rows) {
            if (row.keys.isEmpty()) {
                ++group;
                line = 0;
            }
            const int x = group % columns * width + 1;
            const int y = 1 + group / columns * stride + line++ - offset;
            if (y < 1 || y >= h - 1) continue;
            if (row.keys.isEmpty()) {
                frame.append({x, y, width - 2, row.action, Style::Section});
            } else {
                frame.append({x, y, 16, row.keys, Style::Accent});
                frame.append({x + 17, y, width - 18, row.action});
            }
        }
        auto footer = " " + tr("Esc  Back");
        if (limit) footer += "   j/k  PgUp/PgDn  " + tr("Scroll");
        frame.append({0, h - 1, w, footer, Style::Title});
    }
};
} // namespace Mattermost
