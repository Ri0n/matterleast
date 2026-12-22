// SPDX-License-Identifier: MIT
#include "ConversationBrowser.h"
#include "channel-tree/SidebarItem.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/AttachmentService.h"
#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "navigation/ConversationReference.h"
#include <QNetworkReply>
#include <QStandardPaths>
#include <QTextBoundaryFinder>

namespace Mattermost {
namespace {
const WorkspaceLayout::View* viewFor(const WorkspaceLayout& layout, const QString& id)
{
    for (const auto& view : layout.views)
        if (view.id == id) return &view;
    return nullptr;
}
}
void ConversationBrowser::setupCommands()
{
    connect(&follow, &ThreadFollowModel::changed, this, &ConversationBrowser::changed);
    connect(&follow, &ThreadFollowModel::failed, this, [this] { warn(tr("Subscription failed")); });
    auto update = [this] { if (panel == Panel::Collection) { rebuildChoices(); emit changed(); } };
    connect(&collection, &PostCollectionModel::changed, this, update);
    connect(&collection, &PostCollectionModel::dataChanged, this, update);
}

Account* ConversationBrowser::commandAccount() const
{
    if (reading && active()) return sources.account(active()->location().accountId);
    const auto row = rows.value(selected).index;
    const auto id = row.data(SidebarItem::AccountIdRole).toString();
    return sources.account(id.isEmpty() ? manager.selectedAccountId() : id);
}

void ConversationBrowser::closePanel()
{
    ++panelGeneration;
    panel = Panel::Chat;
    entering = creating = false;
    confirmation.clear();
    prompt.clear();
    panelOwner.clear();
    choices.clear();
    participants.clear();
    people.reset();
    collection.clear();
    choice = 0;
}

void ConversationBrowser::rebuildChoices()
{
    if (panel == Panel::Chat) return;
    const auto previous = choices.value(choice).key;
    choices.clear();
    if (panel == Panel::Activity || panel == Panel::Attention) {
        const auto projection = panel == Panel::Activity ? queue.projectUnread(filters, {}, nullptr)
                                                         : queue.projectAttention({}, nullptr);
        for (const auto& item : projection.rows) {
            auto* owner = queue.account(item.accountId);
            if (!owner || !owner->record()) continue;
            const auto& entry = item.entry;
            auto* room = owner->storage()->getChannelById(entry.channelId);
            if (!room) continue;
            Location target;
            target.accountId = item.accountId;
            target.channelId = entry.channelId;
            target.rootId = entry.threadId;
            target.teamContextId = entry.teamId;
            const auto label = owner->record()->name + " / " + room->display_name
                + (entry.isThread() ? tr(" [thread] ") : " ") + (entry.mentioned ? "@ " : "") + entry.message;
            choices.append(Choice{item.key(), label, target});
        }
    } else if (panel == Panel::Collection && panelOwner) {
        for (int i = 0; i < collection.rowCount(); ++i) {
            const auto row = collection.index(i).data(PostCollectionModel::RowRole).toMap();
            Location target;
            target.accountId = panelOwner->id();
            target.channelId = row.value("channel").toString();
            target.rootId = row.value("root").toString();
            const bool draft = row.value("draft").toBool();
            const auto key = row.value("key").toString();
            if (!draft) {
                target.postId = key;
                target.viewportAnchor = NavigationTabsModel::ViewportAnchor{key, false, 0.5};
            }
            choices.append(Choice{key, row.value("origin").toString() + " | " + row.value("author").toString()
                + "  " + row.value("message").toString(), target, draft});
        }
    } else if (panel == Panel::People && people && people->active()) {
        const auto results = people->project(participants, {});
        for (const auto& item : results.users) {
            if (!item.user || item.disabled || item.user->isLoginUser) continue;
            const auto& user = *item.user;
            choices.append(Choice{user.id, (participants.contains(user.id) ? "[x] " : "[ ] ")
                + user.getDisplayName() + "  @" + user.username, {}});
        }
    } else if (panel == Panel::Views) {
        const auto& layout = manager.layout();
        const auto* view = viewFor(layout, viewId);
        if (view) for (const auto& id : layout.activeProfileAccountIds()) {
            const auto* record = layout.account(id);
            if (record) choices.append(Choice{id, (view->accountIds.contains(id) ? "[x] " : "[ ] ") + record->name, {}});
        }
    }
    choice = qBound(0, choice, qMax(0, int(choices.size()) - 1));
    for (int i = 0; i < choices.size(); ++i)
        if (choices[i].key == previous) { choice = i; break; }
}

void ConversationBrowser::selectChoice()
{
    const auto row = choices.value(choice);
    if (panel == Panel::People && people && people->active() && !creating) {
        if (participants.isEmpty() && !row.key.isEmpty()) participants.insert(row.key);
        if (participants.isEmpty()) return;
        const auto generation = panelGeneration;
        const QPointer<ConversationBrowser> guard(this);
        const auto completed = [guard, generation](const QString& channelId) {
            if (!guard || generation != guard->panelGeneration || !guard->panelOwner) return;
            QTimer::singleShot(0, guard.data(), [guard, generation, channelId] {
                if (!guard || generation != guard->panelGeneration || !guard->panelOwner) return;
                Location target;
                target.accountId = guard->panelOwner->id();
                target.channelId = channelId;
                guard->closePanel();
                if (!guard->open(target)) guard->warn(tr("Conversation unavailable"));
                emit guard->changed();
            });
        };
        creating = true;
        for (const auto& group : people->project(participants, {}).groups) {
            if (UserDiscovery::exactlyMatches(participants, group.participants)) return completed(group.id);
        }
        people->createConversation(participants.values(), completed, [guard, generation](const QString& error) {
            if (!guard || guard->panelGeneration != generation) return;
            guard->creating = false;
            guard->warn(error);
        });
        return;
    }
    if (row.key.isEmpty()) return;
    if (panel == Panel::Views) {
        auto layout = manager.layout();
        const auto* view = viewFor(layout, viewId);
        QString reason;
        if (!view || !layout.setViewMember(viewId, row.key, !view->accountIds.contains(row.key))
            || !manager.applyLayoutEdits(layout, &reason))
            return warn(reason.isEmpty() ? tr("Cannot change view membership") : reason);
        rebuildChoices();
        return;
    }
    if (panel == Panel::Collection && collection.entry(row.key).isEmpty()) return;
    if (panel == Panel::Activity || panel == Panel::Attention) {
        rebuildChoices();
        if (choices.value(choice).key != row.key) return warn(tr("Activity changed. Select again."));
    }
    if (!open(row.target)) return warn(tr("Conversation unavailable"));
    closePanel();
    if (row.draft) {
        compose(false);
        if (editor) editor->selectDraft(row.key);
    }
}

void ConversationBrowser::panelText(const QString& value, bool paste)
{
    if (!confirmation.isEmpty()) {
        if (!paste && value == "y") confirm();
        else confirmation.clear();
    } else if (entering) {
        if (!value.contains('\n') && prompt.size() + value.size() < 8192) prompt += value;
    } else if (!paste) {
        if (value == "j") return panelKey(Key::Down);
        if (value == "k") return panelKey(Key::Up);
        if (panel == Panel::Collection && value == "n") collection.loadMore();
        if (panel == Panel::Activity) {
            if (value == "X") confirmation = tr("Mark all filtered conversations read?");
            if (value == "1" || value == "2" || value == "3") {
                if (value == "1") filters.following = !filters.following;
                if (value == "2") filters.channels = !filters.channels;
                if (value == "3") filters.muted = !filters.muted;
                SidebarQueueSources::saveUnreadFilters(filters);
                rebuildChoices();
            }
        }
        if (panel == Panel::People && !creating && people) {
            const auto id = choices.value(choice).key;
            if (value == " " && !id.isEmpty()) {
                if (!participants.remove(id) && participants.size() < UserDiscovery::MaxRemoteGroupParticipants)
                    participants.insert(id);
                rebuildChoices();
            } else if (value == "/") entering = true;
        }
    }
    emit changed();
}

void ConversationBrowser::panelKey(Key input)
{
    if (!confirmation.isEmpty()) confirmation.clear();
    else if (entering) {
        if (input == Key::Backspace) {
            QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, prompt);
            finder.toEnd();
            const int prev = finder.toPreviousBoundary();
            if (prev >= 0) prompt.truncate(prev);
        } else if (input == Key::Enter) {
            const auto line = prompt.trimmed();
            prompt.clear();
            entering = false;
            if (panel == Panel::People && people) people->setSearchText(line);
            else runCommand(line);
        }
    } else if (input == Key::Enter) selectChoice();
    else if (input == Key::Down && choice + 1 < choices.size()) ++choice;
    else if (input == Key::Up && choice > 0) --choice;
    else if (input == Key::Home) choice = 0;
    else if (input == Key::End) choice = qMax(0, int(choices.size()) - 1);
    emit changed();
}

void ConversationBrowser::paintPanel(Terminal::Frame& frame)
{
    using Style = Terminal::Style;
    const int w = terminal.size().width(), h = terminal.size().height();
    QString title, hints = tr(" j/k Select  Enter Open  Esc Back");
    if (panel == Panel::Activity) {
        title = tr("Activity   1 Threads %1  2 Channels %2  3 Muted %3")
            .arg(filters.following ? "+" : "-").arg(filters.channels ? "+" : "-").arg(filters.muted ? "+" : "-");
        hints += tr("  X Mark filtered read");
    } else if (panel == Panel::Attention) title = tr("Attention");
    else if (panel == Panel::Views) title = tr("Active view   Enter Toggle membership");
    else if (panel == Panel::Collection) {
        title = collection.title();
        if (collection.canLoad()) hints += tr("  n More");
    } else if (panel == Panel::People) {
        title = tr("New conversation   Space Select (%1)   / Filter").arg(participants.size());
    } else title = tr("Commands");
    if (panelOwner && panelOwner->record()) title += " / " + panelOwner->record()->name;
    frame.append({0, 0, w, " " + title, Style::Title});
    if (entering && panel == Panel::Chat) {
        const QStringList lines{"activity  attention  views  dm NAME", "saved  drafts  mentions  pinned",
            "search TEXT  here TEXT  find TEXT", "next  prev  quote  follow  unread",
            "react NAME  save  pin  edit  delete", "attach PATH  get N  cancel"};
        const QStringList sections{tr("Workspace"), tr("Collections"), tr("Search"), tr("Thread"),
                                   tr("Message"), tr("Files")};
        const bool wide = w >= 56;
        const int step = h >= 17 ? 2 : 1;
        for (int i = 0; i < lines.size() && i < h - 3; ++i) {
            const int y = step + i * step;
            if (wide) frame.append({2, y, 14, sections.at(i), Style::Accent});
            frame.append({wide ? 17 : 1, y, w - (wide ? 17 : 1), lines.at(i)});
        }
    } else {
        const int first = qMax(0, choice - h + 4);
        for (int i = first; i < choices.size() && i < first + h - 3; ++i)
            frame.append({0, 1 + i - first, w, (i == choice ? "› " : "  ") + choices[i].label.simplified(),
                          i == choice ? Style::Selected : Style::Normal});
        if (choices.isEmpty()) frame.append({1, 2, w - 1, panel == Panel::Collection ? collection.status() : tr("No results")});
    }
    frame.append({0, h - 2, w, status, Style::Warning});
    frame.append({0, h - 1, w, !confirmation.isEmpty() ? confirmation + tr("  y / Esc")
        : entering ? ":" + prompt + "▏" : hints, Style::Title, entering});
}

void ConversationBrowser::bindFollow()
{
    follow.clear();
    if (!thread) return;
    const auto location = thread->location();
    auto* account = sources.account(location.accountId);
    auto* room = account ? account->storage()->getChannelById(location.channelId) : nullptr;
    if (room && account->backend())
        follow.bind(account->backend(), ThreadFollowModel::teamFor(*account, *room,
                    location.rootId, location.teamContextId), location.rootId);
}

void ConversationBrowser::focusMatch(const QString& id)
{
    if (!thread || !reading || editor || entering || panel != Panel::Chat
        || !confirmation.isEmpty() || id.isEmpty()) return;
    auto target = thread->location();
    target.postId = id;
    target.viewportAnchor = NavigationTabsModel::ViewportAnchor{id, false, 0.5};
    auto searchState = std::move(matches);
    open(target, true);
    matches = std::move(searchState);
    emit changed();
}

void ConversationBrowser::runCommand(const QString& line)
{
    status.clear();
    const auto op = line.section(' ', 0, 0);
    const auto arg = line.section(' ', 1).trimmed();
    if (op == "cancel" && download) { download->abort(); return; }
    if (op == "activity" || op == "attention" || op == "views") {
        panel = op == "views" ? Panel::Views : op == "attention" ? Panel::Attention : Panel::Activity;
        if (panel != Panel::Views) queue.refreshThreads();
        rebuildChoices();
        return;
    }
    auto* account = commandAccount();
    if (!account || !account->storage()) return warn(tr("Choose a server first"));
    auto* backend = account->backend();
    const bool online = backend && !manager.isRetiring(backend)
        && account->state() == AccountConnectionState::Connected;
    const auto target = reading && active() ? active()->location() : Location{};
    auto* room = account->storage()->getChannelById(target.channelId);
    if (op == "dm" && online) {
        panelOwner = account;
        panel = Panel::People;
        people = std::make_unique<UserDiscovery>(*backend, UserSearchOptions{}, UserDiscovery::Mode::ConversationPicker);
        connect(people.get(), &UserDiscovery::resultsChanged, this, [this] { rebuildChoices(); emit changed(); });
        connect(people.get(), &UserDiscovery::groupParticipantsChanged, this, [this] { rebuildChoices(); emit changed(); });
        people->setSearchText(arg);
        rebuildChoices();
        return;
    }
    if (op == "saved" || op == "drafts" || op == "mentions" || op == "pinned"
        || op == "search" || op == "here") {
        if ((op == "pinned" || op == "here") && !room) return warn(tr("Open a channel first"));
        if ((op == "search" || op == "here") && arg.isEmpty()) return warn(tr("Enter search terms"));
        panelOwner = account;
        panel = Panel::Collection;
        using M = PostCollectionModel;
        if (op == "pinned") collection.openPinned(*account, *room);
        else collection.open(*account, op == "saved" ? M::Saved : op == "drafts" ? M::Drafts
            : op == "mentions" ? M::RecentMentions : M::Search,
            op == "here" ? ConversationReference::searchTerms(*room) + arg : arg);
        rebuildChoices();
        return;
    }
    if (!room || room->delete_at || account->storage()->channelMembershipUnconfirmed(room->id))
        return warn(tr("Open a channel first"));
    if (op == "attach" && !arg.isEmpty()) {
        compose(false);
        if (editor) editor->attach(arg);
        return;
    }
    if (!online) return warn(tr("Offline"));
    if (op == "follow" && follow.canToggle()) { follow.toggle(); return; }
    if (op == "find" && thread && !arg.isEmpty()) {
        matches = std::make_unique<ThreadSearch>(account->posts(), *room, target.rootId, nullptr);
        connect(matches.get(), &ThreadSearch::matchSelected, this, &ConversationBrowser::focusMatch);
        connect(matches.get(), &ThreadSearch::changed, this, [this] {
            if (matches) warn(matches->failed() ? tr("Search failed")
                : tr("Thread matches %1 / %2").arg(matches->matchNumber()).arg(matches->matchCount()));
        });
        matches->start(arg);
        return;
    }
    if (op == "next" && matches) return matches->next();
    if (op == "prev" && matches) return matches->previous();
    const auto key = active()->selectedKey();
    const auto* post = active()->post(key);
    if (!post) return warn(tr("Select a server message"));
    if (op == "get") return fetchFile(arg.isEmpty() ? 1 : arg.toInt());
    if (op == "quote") {
        compose(false);
        if (editor) editor->quote(key);
        return;
    }
    if (op == "edit" && post->isOwnPost()) {
        compose(false);
        if (editor) editor->beginEdit(*post);
        return;
    }
    if (op == "delete" && post->isOwnPost()) {
        confirmation = tr("Delete your message? ") + post->message.left(32);
        confirmedKey = key;
        confirmedRevision = post->update_at;
        return;
    }
    if (op == "unread") {
        const QPointer<TimelinePane> pane(active());
        const auto request = pane->rewind(key);
        account->following().requestMarkUnread(account->conversations(), *room, target.rootId,
            key, post->create_at, target.teamContextId, [pane, key, request](bool ok) {
                if (pane && !ok) pane->rewindFailed(key, request);
            });
        return;
    }
    if (op == "save") backend->setPostSaved(key, !backend->isPostFlagged(key));
    else if (op == "pin") backend->setPostPinned(key, room->id, !post->is_pinned);
    else if (op == "react" && !arg.isEmpty() && account->emojiRegistry().resolveByName(arg))
        backend->reactToPost(*post, arg, Backend::ReactionAction::Toggle);
    else return warn(tr("Unknown or unavailable command"));
    status = tr("Request sent");
}

void ConversationBrowser::confirm()
{
    confirmation.clear();
    if (panel == Panel::Activity) {
        const QPointer<ConversationBrowser> guard(this);
        queue.markAllRead(filters, [guard](bool ok) {
            if (guard) guard->warn(ok ? tr("Marked read") : tr("Some requests failed"));
        });
        return;
    }
    if (!reading || !active()) return;
    auto* owner = commandAccount();
    auto* backend = owner ? owner->backend() : nullptr;
    const auto* post = active()->post(confirmedKey);
    if (!backend || manager.isRetiring(backend) || !post || !post->isOwnPost()
        || post->update_at != confirmedRevision || active()->selectedKey() != confirmedKey)
        return warn(tr("Target changed"));
    backend->deletePost(confirmedKey);
}

void ConversationBrowser::fetchFile(int index)
{
    if (download) return warn(tr("A download is active"));
    auto* owner = commandAccount();
    const auto* post = active()->post(active()->selectedKey());
    if (!post || !owner || index < 1 || index > int(post->files.size())) return warn(tr("Choose a file number"));
    const auto& file = *std::next(post->files.begin(), index - 1);
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty() || file.id.isEmpty() || AttachmentService::isLocalOnlyFileId(file.id))
        return warn(tr("Download unavailable"));
    const QPointer<ConversationBrowser> guard(this);
    download = owner->attachments().downloadManagedFile(file.id, file.name, file.size, dir,
        [guard](qint64 done, qint64 total) {
            if (guard) guard->warn(tr("Download %1 / %2 bytes").arg(done).arg(total));
        }, [guard](const QString& path, const QString& error) {
            if (!guard) return;
            guard->download.clear();
            guard->warn(error.isEmpty() ? path : error);
        });
}
} // namespace Mattermost
