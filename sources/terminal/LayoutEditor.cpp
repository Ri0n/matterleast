// SPDX-License-Identifier: MIT
#include "LayoutEditor.h"
#include <QTextBoundaryFinder>

namespace Mattermost {
using Key = Terminal::Key;

LayoutEditor::LayoutEditor(const WorkspaceLayout& source, QString p, QString v, QString a)
    : layout(source)
{
    if (v.isEmpty()) v = layout.activeViewId;
    for (const auto& item : layout.views)
        if (item.id == v && p.isEmpty()) p = item.profileId;
    profileId = ids(Profiles).contains(p) ? p : layout.profiles.first().id;
    const auto choices = ids(Views);
    viewId = choices.contains(v) ? v : choices.first();
    serverId = layout.account(a) ? a : ids(Servers).first();
}

const WorkspaceLayout::Profile& LayoutEditor::profile() const
{
    for (const auto& item : layout.profiles)
        if (item.id == profileId) return item;
    Q_UNREACHABLE();
}

const WorkspaceLayout::View& LayoutEditor::view() const
{
    for (const auto& item : layout.views)
        if (item.id == viewId) return item;
    Q_UNREACHABLE();
}

QStringList LayoutEditor::ids(Column c) const
{
    QStringList result;
    if (c == Profiles) {
        for (const auto& item : layout.profiles) result.append(item.id);
    } else if (c == Views) {
        for (const auto& item : layout.views)
            if (item.profileId == profileId) result.append(item.id);
    } else {
        result = view().accountIds;
        for (const auto& item : layout.accounts)
            if (!result.contains(item.id)) result.append(item.id);
    }
    return result;
}

QString LayoutEditor::current(Column c) const
{
    return c == Profiles ? profileId : c == Views ? viewId : serverId;
}

QString LayoutEditor::label(Column c, const QString& id) const
{
    if (c == Servers) return layout.account(id)->name;
    if (c == Profiles) {
        for (const auto& item : layout.profiles)
            if (item.id == id) return item.name;
    } else {
        for (const auto& item : layout.views)
            if (item.id == id) return item.name;
    }
    return {};
}

void LayoutEditor::select(const QString& id)
{
    if (column == Profiles) {
        profileId = id;
        viewId = ids(Views).first();
    } else if (column == Views) viewId = id;
    if (column == Servers) serverId = id;
    else serverId = ids(Servers).first();
}

void LayoutEditor::toggle(bool connection)
{
    const bool member = profile().accountIds.contains(serverId);
    if (connection) {
        layout.setProfileMember(profileId, serverId, !member);
    } else {
        if (!member) layout.setProfileMember(profileId, serverId, true);
        layout.setViewMember(viewId, serverId, !view().accountIds.contains(serverId));
    }
}

void LayoutEditor::commitName()
{
    const auto title = name.trimmed();
    if (title.isEmpty()) {
        error = tr("Name required");
        return;
    }
    if (mode == Add) {
        const auto id = column == Profiles ? layout.addProfile(title, serverId) : layout.addView(profileId, title);
        if (id.isEmpty()) {
            error = tr("Add a server to the profile first");
            return;
        }
        select(id);
    } else if (column == Profiles) {
        for (auto& item : layout.profiles)
            if (item.id == profileId) item.name = title;
    } else if (column == Views) {
        for (auto& item : layout.views)
            if (item.id == viewId) item.name = title;
    } else {
        for (auto& item : layout.accounts)
            if (item.id == serverId) item.name = title;
    }
    mode = Browse;
}

void LayoutEditor::text(const QString& value, bool paste)
{
    error.clear();
    if (mode == Add || mode == Rename) {
        if (name.size() + value.size() > 128 || value.contains('\n') || value.contains('\r'))
            error = tr("Use one line, up to 128 characters");
        else name += value;
        return;
    }
    if (paste) return;
    if (mode == Remove) {
        if (value == "y") {
            const auto before = ids(column);
            const auto index = before.indexOf(current(column));
            const bool removed = column == Profiles ? layout.removeProfile(profileId) : layout.removeView(viewId);
            if (removed) {
                const auto after = ids(column);
                select(after.at(qMin(index, after.size() - 1)));
            } else error = tr("Keep at least one profile and one view per profile");
            mode = Browse;
        }
        return;
    }
    if (value == "j" || value == "k") key(value == "j" ? Key::Down : Key::Up, 0);
    else if (value == "h" || value == "l") key(value == "h" ? Key::Left : Key::Right, 0);
    else if (value == "J" || value == "K") {
        const int delta = value == "J" ? 1 : -1;
        if (column == Profiles) layout.moveProfile(profileId, delta);
        else if (column == Views) layout.moveView(viewId, delta);
        else if (view().accountIds.contains(serverId)) layout.moveViewMember(viewId, serverId, delta);
        else error = tr("Only visible servers can be moved");
    } else if (value == "r" || (column != Servers && value == "a")) {
        mode = value == "a" ? Add : Rename;
        name.clear();
    } else if (column != Servers && value == "d") mode = Remove;
    else if (column == Servers && (value == " " || value == "p")) toggle(value == "p");
}

LayoutEditor::Result LayoutEditor::key(Key input, int height)
{
    error.clear();
    if (input == Key::Escape) {
        if (mode == Browse) return Result::Cancel;
        mode = Browse;
    } else if (mode == Add || mode == Rename) {
        if (input == Key::Backspace) {
            QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, name);
            finder.toEnd();
            const auto pos = finder.toPreviousBoundary();
            if (pos >= 0) name.truncate(pos);
        } else if (input == Key::Enter || input == Key::Submit) {
            commitName();
            if (input == Key::Submit && mode == Browse) return Result::Save;
        }
    } else if (mode == Browse) {
        if (input == Key::Submit) return Result::Save;
        if (input == Key::Enter && column == Servers) toggle(false);
        else if (input == Key::Tab || input == Key::Right || input == Key::Enter || input == Key::Left)
            column = Column((column + (input == Key::Left ? 2 : 1)) % 3);
        else {
            const auto list = ids(column);
            int row = list.indexOf(current(column));
            const int step = qMax(1, height - 6);
            if (input == Key::Earlier) row -= step;
            if (input == Key::Later) row += step;
            if (input == Key::Home) row = 0;
            if (input == Key::End) row = list.size() - 1;
            if (input == Key::Down) ++row;
            if (input == Key::Up) --row;
            const auto id = list.at(qBound(0, row, int(list.size()) - 1));
            if (id != current(column)) select(id);
        }
    }
    return Result::Continue;
}

void LayoutEditor::paint(Terminal::Frame& frame, QSize size, const QString& warning) const
{
    using Style = Terminal::Style;
    const int w = size.width(), h = size.height(), count = h - 6;
    const bool wide = w >= 90;
    const QString titles[] = {tr("Profiles"), tr("Views"), tr("Servers")};
    frame.append({0, 0, w, " " + tr("Server layout") + "   " + profile().name + " / " + view().name, Style::Title});
    for (auto c : {Profiles, Views, Servers}) {
        if (!wide && c != column) continue;
        const int x = wide ? c * (w / 3) : 0;
        const int width = wide && c != Servers ? w / 3 - 1 : w - x;
        const auto items = ids(c);
        const int index = items.indexOf(current(c));
        const int start = qMax(0, index - count + 1);
        frame.append({x, 1, width, (c == column ? "> " : "  ") + titles[c]
            + QStringLiteral("  %1/%2").arg(index + 1).arg(items.size()), c == column ? Style::Brand : Style::Section});
        for (int i = start; i < items.size() && i < start + count; ++i) {
            const auto& id = items.at(i);
            QString row = i == index ? "› " : "  ";
            if (c == Servers) {
                row += profile().accountIds.contains(id) ? "[+] " : "[ ] ";
                row += view().accountIds.contains(id) ? "[+] " : "[ ] ";
            }
            if (c == Views && id == layout.activeViewId) row += "* ";
            row += label(c, id);
            frame.append({x, 2 + i - start, width, row,
                i != index ? Style::Normal : c == column ? Style::Selected : Style::Active});
        }
    }
    const auto detail = column == Servers ? tr("p Profile   Space View   J/K Move") : tr("a Add   r Rename   d Delete");
    frame.append({1, h - 4, w - 1, detail, Style::Accent});
    QString status = tr("J/K Move   j/k Select   h/l Column");
    if (column == Servers) status = profile().accountIds.contains(serverId)
        ? tr("p removes from all profile views") : tr("Space also adds to profile");
    QString hints = tr(" Tab Next  F4 Save  Esc Cancel");
    if (mode == Add || mode == Rename) {
        const auto prompt = mode == Add ? tr("New name") : tr("Rename");
        frame.append({1, h - 3, 12, prompt, Style::Accent});
        frame.append({13, h - 3, w - 14, name + QChar(0x258f), Style::Active, true});
        hints = tr(" Enter Accept  Esc Back");
    } else {
        if (mode == Remove) {
            status = tr("Delete %1?").arg(label(column, current(column)));
            hints = tr(" y Delete  Esc Back");
        }
        frame.append({1, h - 3, w - 1, status, mode == Remove ? Style::Warning : Style::Muted});
    }
    const QString note = warning.isEmpty() ? error : warning;
    if (note.isEmpty() && column == Servers && mode == Browse)
        frame.append({1, h - 2, w - 1, tr("r Rename") + "   " + layout.account(serverId)->connectionServer(), Style::Muted});
    else frame.append({1, h - 2, w - 1, note, Style::Warning});
    frame.append({0, h - 1, w, hints, Style::Title});
}
}
