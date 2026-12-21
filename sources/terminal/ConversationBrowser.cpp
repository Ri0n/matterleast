// SPDX-License-Identifier: MIT
#include "ConversationBrowser.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/ConversationsManager.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "channel-tree/SidebarItem.h"
#include <QTextBoundaryFinder>
#include <QTimer>

namespace Mattermost {
namespace S = SidebarItem;
using Sources = SidebarChannelSources;

ConversationBrowser::ConversationBrowser(AccountManager& registry, Terminal& tty)
    : manager(registry), terminal(tty), viewId(registry.activeViewId())
{
    sources.bindActivity(model);
    connect(&manager, &AccountManager::layoutChanged, this, &ConversationBrowser::schedule);
    connect(&manager, &AccountManager::activeViewChanged, this, [this] {
        if (viewId != manager.activeViewId()) {
            save();
            clear();
            viewId = manager.activeViewId();
        }
        schedule();
    });
    connect(&sources, &Sources::accountRemoved, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::catalogReady, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::categoriesChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::channelMutedChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::teamMembershipChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::teamLeft, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::directConversationsChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::conversationSearchChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::sessionChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::channelChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::channelLeft, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::followingChanged, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::channelActivityReset, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::profileResolved, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::channelPostActivity, this, &ConversationBrowser::schedule);
    connect(&sources, &Sources::channelActivityChanged, this, &ConversationBrowser::schedule);
    connect(&model, &SidebarTreeModel::dataChanged, this, &ConversationBrowser::changed);
    connect(&model, &SidebarTreeModel::rowsInserted, this, &ConversationBrowser::changed);
    connect(&model, &SidebarTreeModel::rowsRemoved, this, &ConversationBrowser::changed);
    connect(&model, &SidebarTreeModel::rowsMoved, this, &ConversationBrowser::changed);
    connect(&model, &SidebarTreeModel::modelReset, this, &ConversationBrowser::changed);
    reconcile();
}

ConversationBrowser::~ConversationBrowser()
{
    save();
    for (const auto& id : accounts)
        if (auto* owner = sources.account(id)) owner->conversations().setConversationSearchTerm({});
}

void ConversationBrowser::schedule()
{
    if (queued) return;
    queued = true;
    QTimer::singleShot(0, this, &ConversationBrowser::reconcile);
}

void ConversationBrowser::reconcile()
{
    ChannelProjection projection{manager, model, sources, accounts, shared, search};
    projection.sync(true, tr("Direct Messages"));
    BackendChannel* current = nullptr;
    if (active()) {
        const auto address = active()->location();
        auto* owner = sources.account(address.accountId);
        current = owner ? owner->storage()->getChannelById(address.channelId) : nullptr;
        if (!current || current->delete_at || owner->storage()->channelMembershipUnconfirmed(address.channelId)) {
            clear();
            current = nullptr;
        } else {
            channel->updateUnread(*owner, *current);
            if (thread) thread->updateUnread(*owner, *current);
        }
    }
    if (!accounts.isEmpty()) projection.reconcile(current, {});
    queued = false;
    flatten();
    emit changed();
}

void ConversationBrowser::append(SidebarTreeNode& node, const QStringList& path, int depth)
{
    for (int i = 0; i < node.childCount(); ++i) {
        auto* child = node.childNode(i);
        const auto kind = child->data(S::KindRole).toInt();
        if (kind == S::VirtualDestination || child->data(S::ConversationSearchExcludedRole).toBool()) continue;
        auto key = path;
        key << child->data(S::AccountIdRole).toString() << child->data(S::TeamIdRole).toString()
            << QString::number(kind) << child->data(S::IdRole).toString();
        rows.append(Row{model.indexForNode(child), key, depth});
        if (!search.isEmpty() || !child->data(S::CategoryCollapsedRole).toBool())
            append(*child, key, depth + 1);
    }
}

void ConversationBrowser::flatten()
{
    const auto previous = rows.value(selected).path;
    rows.clear();
    if (!accounts.isEmpty()) append(*model.rootNode(), {viewId}, 0);
    selected = qBound(0, selected, qMax(0, int(rows.size()) - 1));
    for (int i = 0; i < rows.size(); ++i)
        if (rows[i].path == previous) { selected = i; break; }
}

void ConversationBrowser::filter(const QString& value)
{
    search = value;
    reconcile();
    if (search.isEmpty()) {
        for (int i = 0; i < rows.size(); ++i)
            if (rows[i].path == beforeSearch) selected = i;
    } else {
        for (int i = 0; i < rows.size(); ++i)
            if (rows[i].index.data(S::KindRole).toInt() == S::Channel) { selected = i; break; }
    }
}

void ConversationBrowser::activate()
{
    if (rows.isEmpty()) return;
    const auto row = rows[selected].index;
    if (!row.isValid()) return;
    if (row.data(S::KindRole).toInt() != S::Channel) {
        auto* branch = model.node(row);
        if (branch && search.isEmpty())
            Sources::saveBranchCollapsed(&manager, *branch, !row.data(S::CategoryCollapsedRole).toBool());
        flatten();
        return;
    }
    Location target;
    target.accountId = row.data(S::AccountIdRole).toString();
    target.teamContextId = row.data(S::TeamIdRole).toString();
    target.channelId = row.data(S::IdRole).toString();
    if (!open(target)) status = tr("Channel unavailable");
}

void ConversationBrowser::save()
{
    if (auto* session = manager.viewSession(viewId); session && active())
        session->updateCurrentBookmark(active()->bookmark());
}

void ConversationBrowser::clear()
{
    thread.reset();
    channel.reset();
    reading = false;
    emit changed();
}

void ConversationBrowser::retire(Account* owner)
{
    if (active() && active()->location().accountId == owner->id()) {
        save();
        clear();
    }
    sources.detach(owner->id(), true);
    schedule();
}

bool ConversationBrowser::open(Location target, bool replay)
{
    if (!target.isChat() || !accounts.contains(target.accountId) || viewId != manager.activeViewId()) return false;
    auto* owner = sources.account(target.accountId);
    if (!owner || !owner->storage() || owner->storage()->channelMembershipUnconfirmed(target.channelId))
        return false;
    auto* room = owner->storage()->getChannelById(target.channelId);
    if (!room || room->delete_at || &room->storage != owner->storage()) return false;
    PostResidencyLease lease;
    if (!target.rootId.isEmpty()) {
        const auto* root = room->postIdToPost.value(target.rootId, nullptr);
        if (root && (root->channel_id != target.channelId || !root->root_id.isEmpty()
                     || root->isDeleted || root->hidden)) return false;
        if (!root && !owner->posts().online()) return false;
        if (root) lease = owner->posts().leasePost(*root);
    }
    const QPointer<BackendChannel> roomGuard(room);
    const QPointer<Account> accountGuard(owner);
    if (!manager.activateView(viewId, target.accountId) || !accountGuard || !roomGuard
        || manager.activeViewId() != viewId || manager.account(target.accountId) != owner
        || owner->storage()->getChannelById(target.channelId) != room)
        return false;
    save();
    const auto make = [&](const Location& address) -> std::unique_ptr<TimelinePane> {
        auto pane = std::make_unique<TimelinePane>();
        if (!pane->bind(*owner, *room, address, viewport())) return {};
        connect(pane.get(), &TimelinePane::changed, this, &ConversationBrowser::changed);
        connect(pane.get(), &TimelinePane::invalidated, this, &ConversationBrowser::clear);
        return pane;
    };
    const bool same = channel && channel->location().accountId == target.accountId
        && channel->location().channelId == target.channelId;
    const bool keep = same && (!target.rootId.isEmpty() || (replay && thread));
    std::unique_ptr<TimelinePane> next, replies;
    if (!keep) {
        auto base = target;
        if (!target.rootId.isEmpty()) {
            base.rootId.clear();
            base.postId.clear();
            base.viewportAnchor.reset();
        }
        next = make(base);
        if (!next) return false;
    }
    if (!target.rootId.isEmpty()) {
        replies = make(target);
        if (!replies) return false;
    }
    thread = std::move(replies);
    if (next) channel = std::move(next);
    channel->setActive(!thread);
    if (auto* session = manager.viewSession(viewId); session && !replay) session->recordVisit(target);
    reading = true;
    searching = false;
    status.clear();
    schedule();
    return true;
}

void ConversationBrowser::navigate(bool forward)
{
    auto* session = manager.viewSession(viewId);
    if (!session) return;
    save();
    const auto snapshot = session->snapshot();
    const auto& history = forward ? snapshot.forward : snapshot.back;
    if (history.isEmpty() || !open(history.last(), true)) {
        status = tr("History target unavailable");
        return;
    }
    if (forward) session->goForward(); else session->goBack();
}

void ConversationBrowser::parent()
{
    save();
    thread.reset();
    channel->setActive(true);
    if (auto* session = manager.viewSession(viewId)) session->returnTo(channel->bookmark());
}

bool ConversationBrowser::back()
{
    status.clear();
    if (reading && thread) parent();
    else if (reading) reading = false;
    else if (searching || !search.isEmpty()) {
        searching = false;
        filter({});
    } else return false;
    emit changed();
    return true;
}

void ConversationBrowser::text(const QString& value, bool paste)
{
    if (searching) {
        if (!value.contains('\n') && search.size() + value.size() <= 128) filter(search + value);
    } else if (!paste && reading && (value == "u" || value == "U")) active()->jumpToUnread();
    else if (!paste && reading && (value == "t" || value == "T")) key(Key::Enter);
    else if (!paste && !reading && value == "/") key(Key::Search);
    emit changed();
}

void ConversationBrowser::key(Key input)
{
    status.clear();
    if (input == Key::Search) {
        reading = false;
        if (!searching) beforeSearch = rows.value(selected).path;
        searching = true;
    } else if (input == Key::Back || input == Key::Forward) {
        navigate(input == Key::Forward);
    } else if (reading) {
        if (input == Key::Enter && !thread) {
            const auto id = channel->selectedRoot();
            auto target = channel->location();
            target.rootId = id;
            target.postId.clear();
            target.viewportAnchor.reset();
            if (id.isEmpty() || !open(target)) status = tr("Thread unavailable");
        } else if (input == Key::Tab) reading = false;
        else if (input == Key::Up || input == Key::Down || input == Key::Earlier
                 || input == Key::Later || input == Key::End) active()->scroll(input);
    } else if (input == Key::Backspace && searching) {
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, search);
        finder.toEnd();
        const auto pos = finder.toPreviousBoundary();
        if (pos >= 0) filter(search.left(pos));
    } else if (input == Key::Tab && active()) {
        reading = true;
        searching = false;
    } else if (input == Key::Enter) activate();
    else if (input == Key::Down && selected + 1 < rows.size()) ++selected;
    else if (input == Key::Up && selected > 0) --selected;
    else if ((input == Key::Left || input == Key::Right) && !rows.isEmpty()) {
        const auto row = rows[selected].index;
        if (row.data(S::KindRole).toInt() != S::Channel &&
            row.data(S::CategoryCollapsedRole).toBool() == (input == Key::Right)) activate();
    }
    emit changed();
}

int ConversationBrowser::sideWidth() const
{
    const auto size = terminal.size();
    return size.width() >= 100 && size.height() >= 18 ? qBound(24, size.width() / 4, 38) : 0;
}

QSize ConversationBrowser::viewport() const
{
    return {terminal.size().width() - sideWidth() - 3, terminal.size().height() - 4};
}

void ConversationBrowser::paint(Terminal::Frame& frame)
{
    using Style = Terminal::Style;
    flatten();
    const int w = terminal.size().width(), h = terminal.size().height(), side = sideWidth();
    const int count = h - 4;
    const QString heading = reading && thread ? tr("Thread") : reading ? tr("Channel") : tr("Channels");
    frame.append({0, 0, w, " MatterLeast   /   " + heading, Style::Title});
    if (side || !reading) {
        const int width = side ? side : w;
        frame.append({0, 1, width, searching || !search.isEmpty() ? "/ " + search : tr("Channels"), Style::Accent});
        const int start = qMax(0, selected - count + 1);
        for (int i = start; i < rows.size() && i < start + count; ++i) {
            const auto& row = rows[i];
            const auto& idx = row.index;
            const bool branch = idx.data(S::KindRole).toInt() != S::Channel;
            QString label(row.depth * 2, ' ');
            if (branch) label += idx.data(S::CategoryCollapsedRole).toBool() ? "+ " : "- ";
            else label += idx.data(S::UnreadRole).toInt() ? "* " : "# ";
            label += idx.data().toString();
            frame.append({0, 2 + i - start, width, label, i == selected ? Style::Selected : Style::Normal});
        }
        if (rows.isEmpty()) frame.append({0, 2, width, search.isEmpty() ? tr("No channels") : tr("No matches")});
    }
    if ((side || reading) && active()) {
        const auto& address = active()->location();
        const auto* owner = sources.account(address.accountId);
        const auto* room = owner ? owner->storage()->getChannelById(address.channelId) : nullptr;
        if (room && owner->record()) {
            frame.append({side + 1, 1, w - side - 1, owner->record()->name + " / " + room->display_name, Style::Accent});
            active()->paint(terminal, frame, side + 2, viewport().width(), count);
        }
    }
    frame.append({0, h - 2, w, status, Style::Warning});
    frame.append({0, h - 1, w, reading ? tr(" Up/Down  PgUp/PgDn  End  u Unread  t Thread  Esc Back  F7/F8 History")
                                        : tr(" / Filter  Enter Open  F2 Servers  F10 Quit"), Style::Title});
}

} // namespace Mattermost
