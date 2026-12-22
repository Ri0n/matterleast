// SPDX-License-Identifier: MIT
#include "ConversationBrowser.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/ConversationsManager.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/PendingPostService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "channel-tree/SidebarItem.h"
#include <QTextBoundaryFinder>
#include <QTimer>
#include <QUrl>

namespace Mattermost {
namespace S = SidebarItem;
using Sources = SidebarChannelSources;

ConversationBrowser::ConversationBrowser(AccountManager& registry, Terminal& tty)
    : queue(nullptr, queueModel, [this] { schedule(); }, [this](const QString&, const BackendUser&) { schedule(); })
    , filters(SidebarQueueSources::loadUnreadFilters())
    , manager(registry), terminal(tty), viewId(registry.activeViewId())
{
    setupCommands();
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
    flush();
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
    const auto owners = projection.sync(true, tr("Direct Messages"));
    if (queue.accounts() != owners) queue.setAccounts(owners);
    rebuildChoices();
    BackendChannel* current = nullptr;
    if (active()) {
        const auto address = active()->location();
        auto* owner = sources.account(address.accountId);
        current = owner ? owner->storage()->getChannelById(address.channelId) : nullptr;
        if (!current || current->delete_at || owner->storage()->channelMembershipUnconfirmed(address.channelId)) {
            clear();
            current = nullptr;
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
    closePanel();
    matches.reset();
    follow.clear();
    flush();
    editor.reset();
    hints.reset();
    thread.reset();
    channel.reset();
    reading = false;
    emit changed();
}

bool ConversationBrowser::retire(Account* owner)
{
    const bool affected = active() && active()->location().accountId == owner->id();
    const bool lostChat = affected && reading && panel == Panel::Chat;
    if (affected) {
        save();
        clear();
    }
    if (panelOwner == owner) closePanel();
    auto owners = queue.accounts();
    owners.remove(owner->id());
    queue.setAccounts(owners);
    sources.detach(owner->id(), true);
    schedule();
    return lostChat;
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
        const auto g = geometry(!target.rootId.isEmpty());
        const int width = g.divider && address.rootId.isEmpty() ? g.divider - g.side - 2 : g.width();
        if (!pane->bind(manager, *owner, *room, address, QSize(width, g.rows))) return {};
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
    matches.reset();
    bindFollow();
    if (auto* session = manager.viewSession(viewId); session && !replay) session->recordVisit(target);
    reading = true;
    active()->requestRead();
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
    matches.reset();
    follow.clear();
    channel->setActive(true);
    channel->requestRead();
    if (auto* session = manager.viewSession(viewId)) session->returnTo(channel->bookmark());
}

bool ConversationBrowser::back()
{
    status.clear();
    cancelId.clear();
    prefixG = false;
    if (!confirmation.isEmpty()) confirmation.clear();
    else if (entering) { entering = false; prompt.clear(); }
    else if (panel != Panel::Chat) closePanel();
    else if (editor) {
        if (flush()) editor.reset();
    } else if (help) help = false;
    else if (hints) hints.reset();
    else if (reading && thread) parent();
    else if (reading) reading = false;
    else if (searching || !search.isEmpty()) {
        searching = false;
        filter({});
    } else return false;
    emit changed();
    return true;
}

void ConversationBrowser::nextUnread()
{
    if (searching || !search.isEmpty()) {
        searching = false;
        filter({});
    }
    // Walk the full tree, including collapsed categories. Do not open a
    // duplicate occurrence of the current conversation.
    QVector<QPersistentModelIndex> targets;
    const auto collect = [&](auto&& self, SidebarTreeNode* node) -> void {
        for (int i = 0; i < node->childCount(); ++i) {
            auto* child = node->childNode(i);
            if (child->data(S::KindRole).toInt() == S::Channel)
                targets.append(model.indexForNode(child));
            else self(self, child);
        }
    };
    collect(collect, model.rootNode());
    const auto here = active() ? active()->location() : Location{};
    int start = 0;
    const auto same = [&](const QModelIndex& row) {
        return row.data(S::AccountIdRole).toString() == here.accountId
            && row.data(S::IdRole).toString() == here.channelId;
    };
    for (int i = 0; i < targets.size(); ++i)
        if (same(targets[i])) { start = i + 1; break; }
    QModelIndex best;
    for (int i = 0; i < targets.size(); ++i) {
        const auto& row = targets[(start + i) % targets.size()];
        const auto type = row.data(S::ChannelTypeRole).toInt();
        const bool mention = row.data(S::MentionedRole).toBool();
        if (same(row) || (!mention && (!row.data(S::UnreadRole).toBool() || row.data(S::MutedRole).toBool())))
            continue;
        if (!best.isValid()) best = row;
        if (mention || type == BackendChannel::directChannel || type == BackendChannel::groupChannel) {
            best = row;
            break;
        }
    }
    if (!best.isValid()) {
        status = tr("No other unread channels");
        return;
    }
    Location target;
    target.accountId = best.data(S::AccountIdRole).toString();
    target.channelId = best.data(S::IdRole).toString();
    target.teamContextId = best.data(S::TeamIdRole).toString();
    if (!open(target)) status = tr("Channel unavailable");
}

void ConversationBrowser::showHints()
{
    hintTargets.clear();
    if (reading) {
        for (const auto& root : active()->visibleRoots()) hintTargets.append(QStringList{root.first});
    } else {
        const int count = geometry(bool(thread)).rows;
        const int start = sidebarStart(count);
        for (int i = start; i < rows.size() && i < start + count; ++i)
            if (rows[i].index.data(S::KindRole).toInt() == S::Channel) hintTargets.append(rows[i].path);
    }
    if (hintTargets.isEmpty()) status = tr("No visible targets");
    else hints.emplace(int(hintTargets.size()));
}

void ConversationBrowser::typeHint(QChar key)
{
    const auto index = hints->type(key.unicode());
    if (index < 0) return;
    hints.reset();
    const auto& target = hintTargets[index];
    if (reading) {
        if (active()->selectRoot(target.first())) return this->key(Key::Enter);
    } else {
        flatten();
        const int count = geometry(bool(thread)).rows;
        const int start = sidebarStart(count);
        for (int i = start; i < rows.size() && i < start + count; ++i)
            if (rows[i].path == target) {
                selected = i;
                return activate();
            }
    }
    status = tr("Target changed");
}

void ConversationBrowser::compose(bool recovered)
{
    const auto& address = active()->location();
    auto* owner = sources.account(address.accountId);
    if (!owner) return;
    status.clear();
    editor = std::make_unique<Composer>(manager, *owner, address.channelId, address.rootId, recovered);
    connect(editor.get(), &Composer::changed, this, &ConversationBrowser::changed);
    connect(editor.get(), &Composer::editApplied, this, [this] {
        editor.release()->deleteLater();
        status = tr("Message edited");
        emit changed();
    });
    connect(editor.get(), &Composer::queued, this, [this] {
        editor.release()->deleteLater();
        if (active()) active()->scroll(Key::End);
        status = tr("Queued");
        emit changed();
    });
}

void ConversationBrowser::pendingAction(bool retry)
{
    const auto& address = active()->location();
    auto* owner = sources.account(address.accountId);
    const auto id = active()->selectedKey();
    const auto* post = owner ? owner->outbox().pendingPost(id) : nullptr;
    if (!post || post->channelId != address.channelId || post->rootId != address.rootId
        || post->state == PendingPostState::Sending) {
        status = tr("No actionable pending message");
        cancelId.clear();
        return;
    }
    if (!retry && cancelId != id) {
        cancelId = id;
        status = tr("Press x again to cancel locally. Delivery may still occur.");
        return;
    }
    cancelId.clear();
    if (retry) {
        if (post->state != PendingPostState::Failed || !owner->backend()
            || manager.isRetiring(owner->backend()) || !owner->outbox().retry(id)) {
            status = tr("Cannot retry");
            return;
        }
        status = tr("Retry requested");
    } else status = owner->outbox().cancel(id) ? tr("Cancelled locally") : tr("Cannot cancel");
}

void ConversationBrowser::text(const QString& original, bool paste)
{
    const auto value = !paste && !editor && !help && !hints && !searching && !entering
        && confirmation.isEmpty() && panel == Panel::Chat ? bindings.value(original, original) : original;
    dispatch(value, paste);
}

void ConversationBrowser::dispatch(const QString& value, bool paste)
{
    if (entering || !confirmation.isEmpty() || panel != Panel::Chat) return panelText(value, paste);
    if (paste || value != "x") cancelId.clear();
    if (editor) {
        status.clear();
        editor->insert(value, paste);
        emit changed();
        return;
    }
    if (help) {
        if (!paste && value == "?") key(Key::Help);
        if (!paste && value == "j") key(Key::Down);
        if (!paste && value == "k") key(Key::Up);
        return;
    }
    if (hints) {
        if (!paste && value.size() == 1) typeHint(value.front());
    } else if (searching) {
        if (!value.contains('\n') && search.size() + value.size() <= 128) filter(search + value);
    } else if (!paste && value == ":") {
        entering = true;
        prompt.clear();
        status.clear();
    } else if (!paste && value == "a") runCommand("activity");
    else if (!paste && value == "A") runCommand("attention");
    else if (!paste && reading && value == "q") runCommand("quote");
    else if (!paste && reading && value == "s") runCommand("save");
    else if (!paste && reading && value == "F") runCommand("follow");
    else if (!paste && reading && (value == "i" || value == "D")) compose(value == "D");
    else if (!paste && reading && (value == "r" || value == "x")) pendingAction(value == "r");
    else if (!paste && value == "g" && !prefixG) {
        prefixG = true;
        status = tr("g: press g again for top");
        emit changed();
        return;
    } else if (!paste && value == "g" && prefixG) key(Key::Home);
    else if (!paste && value == "G") key(Key::End);
    else if (!paste && value == "j") key(Key::Down);
    else if (!paste && value == "k") key(Key::Up);
    else if (!paste && value == "h") key(reading ? Key::Tab : Key::Left);
    else if (!paste && value == "l") key(reading ? Key::Enter : Key::Right);
    else if (!paste && value == "?") key(Key::Help);
    else if (!paste && value == "f") key(Key::Hints);
    else if (!paste && value == "n") key(Key::NextUnread);
    else if (!paste && reading && (value == "u" || value == "U" || value == "m")) {
        if (value != "m") active()->jumpToUnread();
        active()->requestRead();
    }
    else if (!paste && reading && (value == "t" || value == "T")) key(Key::Enter);
    else if (!paste && value == "/") key(Key::Search);
    prefixG = false;
    emit changed();
}

int ConversationBrowser::sidebarStart(int count)
{
    if (!reading) sidebarOffset = qBound(selected - count + 1, sidebarOffset, selected);
    sidebarOffset = qBound(0, sidebarOffset, qMax(0, int(rows.size()) - count));
    return sidebarOffset;
}

void ConversationBrowser::click(int x, int y)
{
    const auto size = terminal.size();
    if (entering || !confirmation.isEmpty() || hints || help || editor || panel == Panel::Preview) return;
    if (panel != Panel::Chat) {
        const int index = qMax(0, choice - size.height() + 4) + y - 1;
        if (y >= 1 && y < size.height() - 2 && index >= 0 && index < choices.size()) {
            choice = index;
            if (panel == Panel::People) panelText(" ", false);
            else if (panel != Panel::Views) selectChoice();
            emit changed();
        }
        return;
    }
    if (y == 0 && size.width() >= 54 && x >= size.width() - 21) return dispatch("a", false);
    if (y == size.height() - 1) {
        for (const auto& action : std::as_const(actionsAt)) {
            if (x >= action.first) continue;
            const auto keyName = action.second;
            if (keyName == "Enter") return key(Key::Enter);
            if (keyName == "Esc" || keyName == "Backspace") { back(); return; }
            if (keyName == "F2") { emit showServers(); return; }
            return dispatch(keyName, false);
        }
        return;
    }
    const auto g = geometry(bool(thread));
    const int track = g.side ? g.side : size.width() - 1;
    if ((g.side || !reading) && x == track && rows.size() > g.rows && y >= 2 && y < g.rows + 2) {
        const int limit = int(rows.size()) - g.rows;
        const int relative = selected - sidebarStart(g.rows);
        sidebarOffset = qRound(double(y - 2) * limit / (g.rows - 1));
        if (!reading) selected = sidebarOffset + relative;
        emit changed();
        return;
    }
    if (x < g.side || (!g.side && !reading)) {
        if (y == 1) return key(Key::Search);
        const int index = sidebarStart(g.rows) + y - 2;
        if (y < 2 || y >= g.rows + 2 || index >= rows.size()) return;
        reading = false;
        selected = index;
        activate();
        emit changed();
        return;
    }
    if (!active() || x <= g.side || x >= g.right || searching) return;
    const bool inParent = g.divider && x < g.divider;
    auto* pane = inParent ? channel.get() : active();
    const auto hit = pane->pick(x, y);
    if (!hit) return;
    if (inParent) parent();
    reading = true;
    status.clear();
    using Hit = TimelinePane::Hit;
    if (hit->kind == Hit::Replies) return key(Key::Enter);
    if (hit->kind == Hit::Reaction) runCommand("react " + hit->value);
    if (hit->kind == Hit::File) fetchFile(hit->value.toInt());
    if (hit->kind == Hit::Url) {
        const QUrl url(hit->value, QUrl::StrictMode);
        if (url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty()
            && (url.scheme() == "https" || url.scheme() == "http")) {
            if (!launch("xdg-open", {url.toString(QUrl::FullyEncoded)}))
                status = tr("Cannot open link");
        } else status = tr("Invalid link");
    }
    emit changed();
}

void ConversationBrowser::wheel(Key direction, int x, int y)
{
    if (entering || hints || !confirmation.isEmpty()) return;
    const bool up = direction == Key::WheelUp;
    if (help || panel != Panel::Chat) return key(up ? Key::Up : Key::Down);
    const auto size = terminal.size();
    if (x < 0 || x >= size.width() || y < 1 || y >= size.height() - 2) return;
    const auto g = geometry(bool(thread));
    const int side = g.side;
    if (y > g.rows + 1) return;
    if (x < side || (!side && !reading)) {
        const int count = g.rows;
        const int limit = qMax(0, int(rows.size()) - count);
        sidebarOffset = qBound(0, sidebarStart(count) + (up ? -3 : 3), limit);
        if (!reading && !rows.isEmpty())
            selected = qBound(sidebarOffset, selected, sidebarOffset + count - 1);
        emit changed();
    } else if (g.divider && x > side && x < g.divider) {
        channel->scroll(direction);
        emit changed();
    } else if (x > g.left() && reading && !editor && active()) {
        cancelRead();
        key(direction);
    }
}

void ConversationBrowser::key(Key input)
{
    if (!reading || panel != Panel::Chat) {
        if (input == Key::WheelUp) input = Key::Up;
        if (input == Key::WheelDown) input = Key::Down;
    }
    if (entering || !confirmation.isEmpty() || panel != Panel::Chat) return panelKey(input);
    if (!editor && input == Key::Submit) return;
    status.clear();
    prefixG = false;
    cancelId.clear();
    if (editor) {
        editor->key(input);
        emit changed();
        return;
    }
    if (input == Key::Help) {
        hints.reset();
        shortcuts.reset();
        help = !help;
        emit changed();
        return;
    }
    if (help) {
        shortcuts.move(input, terminal.size().height());
        emit changed();
        return;
    }
    if (hints && input == Key::Backspace) {
        hints->backspace();
        emit changed();
        return;
    }
    hints.reset();
    if (input == Key::Switcher) {
        if (!search.isEmpty()) filter({});
        searching = false;
        panel = Panel::Switcher;
        prompt.clear();
        choice = 0;
        rebuildChoices();
    } else if (input == Key::Hints && !searching) showHints();
    else if (input == Key::NextUnread) nextUnread();
    else if (input == Key::Search) {
        reading = false;
        if (!searching) beforeSearch = rows.value(selected).path;
        searching = true;
    } else if (input == Key::Back || input == Key::Forward) {
        navigate(input == Key::Forward);
    } else if (reading) {
        if (input == Key::Backspace && thread) parent();
        else if (input == Key::Enter && !thread) {
            if (channel->selectedKey().isEmpty()) return warn(tr("Select a message with j/k or click"));
            const auto id = channel->selectedRoot();
            auto target = channel->location();
            target.rootId = id;
            target.postId.clear();
            target.viewportAnchor.reset();
            if (id.isEmpty() || !open(target)) status = tr("Thread unavailable");
        } else if (input == Key::Tab) reading = false;
        else if (input == Key::Up || input == Key::Down || input == Key::Earlier
                 || input == Key::WheelUp || input == Key::WheelDown || input == Key::Later || input == Key::End || input == Key::Home) {
            active()->scroll(input);
            active()->requestRead();
        }
    } else if (input == Key::Backspace && searching) {
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, search);
        finder.toEnd();
        const auto pos = finder.toPreviousBoundary();
        if (pos >= 0) filter(search.left(pos));
    } else if (input == Key::Tab && active()) {
        reading = true;
        searching = false;
    } else if (input == Key::Enter) activate();
    else if (input == Key::Earlier || input == Key::Later) {
        // Keep one row of context and move the cursor with the viewport.
        const int count = geometry(bool(thread)).rows;
        const int delta = (input == Key::Earlier ? -1 : 1) * (count - 1);
        sidebarOffset = qBound(0, sidebarStart(count) + delta, qMax(0, int(rows.size()) - count));
        selected = qBound(0, selected + delta, qMax(0, int(rows.size()) - 1));
    } else if (input == Key::Home) selected = 0;
    else if (input == Key::End) selected = qMax(0, int(rows.size()) - 1);
    else if (input == Key::Right && rows.value(selected).index.data(S::KindRole).toInt() == S::Channel) activate();
    else if (input == Key::Down && selected + 1 < rows.size()) ++selected;
    else if (input == Key::Up && selected > 0) --selected;
    else if ((input == Key::Left || input == Key::Right) && !rows.isEmpty()) {
        const auto row = rows[selected].index;
        if (row.data(S::KindRole).toInt() != S::Channel &&
            row.data(S::CategoryCollapsedRole).toBool() == (input == Key::Right)) activate();
    }
    emit changed();
}

ConversationBrowser::Geometry ConversationBrowser::geometry(bool withThread) const
{
    const auto size = terminal.size();
    const int w = size.width(), h = size.height();
    const bool framed = w >= 120 && h >= 24;
    const int side = w >= 100 && h >= 18
        ? qBound(22, preferredSide ? preferredSide : qMin(38, w / 4), qMin(60, w - 68)) : 0;
    const int right = w - 1;
    // Allow 50 text cells in each pane plus gutters and the shared separator.
    const int divider = withThread && side && right - side >= 104
        ? right - qBound(52, (right - side) * 45 / 100, 92) : 0;
    return {side, divider, right, h - (framed ? 5 : 4), framed};
}

void ConversationBrowser::cancelRead(bool pause)
{
    if (active()) active()->cancelRead(pause);
}

void ConversationBrowser::frameWritten(quint64 ticket, bool current)
{
    if (panel == Panel::Chat && !entering && confirmation.isEmpty()
        && active() && reading && !help && !editor && !searching && !hints)
        active()->frameWritten(ticket, current);
}

void ConversationBrowser::paint(Terminal::Frame& frame, quint64 ticket)
{
    using Style = Terminal::Style;
    flatten();
    const auto g = geometry(bool(thread));
    const int w = terminal.size().width(), h = terminal.size().height(), side = g.side;
    const int count = g.rows;
    if (panel != Panel::Chat || entering || !confirmation.isEmpty()) return paintPanel(frame);
    if (help) return shortcuts.paint(frame, terminal.size(), false);
    QString heading = reading && thread ? tr("Thread") : reading ? tr("Channel") : tr("Channels");
    if (reading && active()) {
        auto* owner = sources.account(active()->location().accountId);
        auto* backend = owner ? owner->backend() : nullptr;
        using State = WebSocketConnector::ConnectionState;
        const auto state = backend && !manager.isRetiring(backend)
            ? backend->webSocketConnectionState() : State::Disconnected;
        heading += QStringLiteral(" · ");
        switch (state) {
        case State::Connected: heading += tr("Live"); break;
        case State::Connecting: heading += tr("Connecting"); break;
        case State::WaitingForReconnect:
            heading += tr("Retrying");
            if (w >= 96 && !editor) heading += QStringLiteral("  :reconnect");
            break;
        case State::Disconnected: heading += tr("No stream"); break;
        }
    }
    const auto badge = queue.projectUnread(filters, {}, nullptr, false).count;
    updateActivity(badge);
    const int brand = side ? side : 14;
    frame.append({0, 0, brand, " MatterLeast", Style::Brand});
    frame.append({brand, 0, w - brand - (w >= 54 ? 21 : 0), "  " + heading, Style::Title});
    if (w >= 54) frame.append({w - 21, 0, 21, tr("   Activity %1").arg(badge), badge ? Style::Active : Style::Title});
    if (g.framed) {
        QString top(w, QChar(0x2500)), bottom = top;
        top[0] = QChar(0x256d);
        top[w - 1] = QChar(0x256e);
        bottom[0] = QChar(0x2570);
        bottom[w - 1] = QChar(0x256f);
        for (int x : {side, g.divider}) {
            if (!x) continue;
            top[x] = QChar(0x252c);
            bottom[x] = QChar(0x2534);
        }
        frame.append({0, 1, w, top, Style::Divider});
        frame.append({0, h - 3, w, bottom, Style::Divider});
    }
    for (int x : {0, side, g.divider, g.right}) {
        if (!g.framed && (!x || x == g.right)) continue;
        if (!x && !side) continue;
        for (int y = 2; y < count + 2; ++y)
            frame.append({x, y, 1, QStringLiteral("│"), Style::Divider});
    }
    const int inset = g.framed ? 1 : 0;
    if (side || !reading) {
        const int width = side ? side : w;
        frame.append({2 * inset, 1, width - 3 * inset, searching || !search.isEmpty() ? " / " + search : " " + tr("/ Filter") + " ",
                      searching ? Style::Active : Style::Muted});
        const int start = sidebarStart(count);
        const bool overflow = rows.size() > count;
        const int track = side ? side : w - 1;
        if (overflow) {
            const int length = qBound(1, qRound(double(count) * count / rows.size()), count - 1);
            const int top = qRound(double(start) * (count - length) / (rows.size() - count));
            for (int i = 0; i < count; ++i) {
                const bool thumb = i >= top && i < top + length;
                frame.append({track, i + 2, 1, thumb ? QStringLiteral("█") : QStringLiteral("│"),
                              thumb ? Style::Accent : Style::Divider});
            }
        }
        for (int i = start; i < rows.size() && i < start + count; ++i) {
            const auto& row = rows[i];
            const auto& idx = row.index;
            const bool branch = idx.data(S::KindRole).toInt() != S::Channel;
            const bool focused = i == selected && !reading;
            const bool mentioned = idx.data(S::MentionedRole).toBool();
            const bool unread = idx.data(S::UnreadRole).toBool();
            const bool muted = idx.data(S::MutedRole).toBool();
            const int type = idx.data(S::ChannelTypeRole).toInt();
            const bool direct = type == BackendChannel::directChannel || type == BackendChannel::groupChannel;
            const bool current = !branch && active()
                && active()->location().accountId == idx.data(S::AccountIdRole).toString()
                && active()->location().channelId == idx.data(S::IdRole).toString();
            const int y = 2 + i - start;
            const int pad = qMin(5, 1 + row.depth);
            const auto style = focused ? Style::Selected : current ? Style::Active :
                mentioned ? Style::Warning : unread ? Style::Accent :
                branch ? Style::Section : muted ? Style::Muted : Style::Normal;
            QString marker;
            if (branch) marker = idx.data(S::CategoryCollapsedRole).toBool() ? "▸ " : "▾ ";
            else if (mentioned) marker = "@ ";
            else if (unread) marker = "● ";
            else if (muted) marker = "~ ";
            else marker = direct ? "· " : "# ";
            QString label(pad, ' ');
            if (focused || current) label[0] = focused ? QChar(0x203a) : QChar(0x2502);
            frame.append({inset, y, (overflow ? track : width) - inset, label + marker + idx.data().toString(), style});
        }
        if (rows.isEmpty()) frame.append({inset, 2, width - inset, search.isEmpty() ? tr("No channels") : tr("No matches")});
    }
    if (side && !active()) {
        const int left = side + 2 + qMax(0, (w - side - 44) / 2);
        const int center = h / 2 - 2;
        frame.append({left, center, 40, tr("Open a conversation"), Style::Accent});
        frame.append({left, center + 2, 40, tr("Enter   Open selected channel")});
        frame.append({left, center + 3, 40, tr("/       Find channel")});
        frame.append({left, center + 4, 40, tr("n       Next unread")});
        frame.append({left, center + 5, 40, tr("?       Keyboard shortcuts"), Style::Muted});
    }
    if ((side || reading) && active()) {
        const auto& address = active()->location();
        const auto* owner = sources.account(address.accountId);
        const auto* room = owner ? owner->storage()->getChannelById(address.channelId) : nullptr;
        if (room && owner->record()) {
            const int end = g.divider ? g.divider : g.right;
            const auto title = room->display_name + "  ·  " + owner->record()->name;
            frame.append({side + 1 + inset, 1, end - side - 1 - 2 * inset, " " + title + " ", Style::Section});
            if (g.divider) {
                channel->paint(terminal, frame, side + 2, end - side - 2, count);
                frame.append({end + 1 + inset, 1, g.width() - 2, " " + tr("Thread") + "  ·  " + room->display_name + " ", Style::Accent});
            }
            const int height = editor ? qBound(3, h / 4, 7) : 0;
            active()->paint(terminal, frame, g.left() + 2, g.width(), count - height);
            if (reading && !editor && !hints && !searching && terminal.foreground())
                active()->stageRead(ticket);
            if (editor) {
                editor->paint(terminal, frame, g.left() + 2, g.width(), height, h - 2 - inset);
                frame.append({side + 2, h - 2, w - side - 3, status, Style::Warning});
                return;
            }
        }
    }
    if (hints) {
        auto mark = [&](const QStringList& path, int x, int y) {
            const int i = hintTargets.indexOf(path);
            if (i < 0 || !hints->matches(i)) return;
            const auto label = QString::fromStdString(hints->label(i));
            frame.append({x, y, int(label.size()) + 2, "[" + label + "]", Style::Selected});
        };
        if (reading) {
            for (const auto& root : active()->visibleRoots()) mark({root.first}, g.left() + 1, root.second);
        } else {
            const int start = sidebarStart(count);
            for (int i = start; i < rows.size() && i < start + count; ++i)
                mark(rows[i].path, inset, 2 + i - start);
        }
    }
    auto notice = status;
    if (notice.isEmpty() && reading && active()) {
        const auto names = active()->typing();
        if (!names.isEmpty()) notice = tr("Typing %1").arg(names);
        else if (thread && follow.known()) notice = follow.following() ? tr("Following   F Unfollow") : tr("F Follow");
    }
    if (hints) notice = tr("Hints: type label or Esc");
    frame.append({1, h - 2, w - 2, notice, Style::Warning});
    QString actions = !reading ? tr(" Enter Open   / Filter   ? Help")
        : thread ? tr(" i Write   Backspace Back   ? Help") : tr(" i Write   t Thread   ? Help");
    if (w >= 64) actions += tr("   a Activity   : Commands");
    if (w >= 90) actions += reading ? tr("   q Quote   Esc Back") : tr("   n Unread   F2 Servers");
    actionsAt.clear();
    int end = 1;
    for (const auto& label : actions.trimmed().split("   ", Qt::SkipEmptyParts)) {
        end += terminal.cells(label);
        actionsAt.append(qMakePair(end, label.section(' ', 0, 0)));
        end += 3;
    }
    frame.append({0, h - 1, w, actions, Style::Title});
}

} // namespace Mattermost
