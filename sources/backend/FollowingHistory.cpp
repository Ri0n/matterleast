// SPDX-License-Identifier: LGPL-3.0-or-later
#include "FollowingModel.h"
#include "Backend.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace Mattermost {
namespace {
FollowingModel::Summary historySummary(const FollowingModel::Entry& entry)
{
    FollowingModel::Summary row;
    row.id = entry.threadId;
    row.channelId = entry.channelId;
    row.teamId = entry.teamId;
    row.hasAttachment = entry.hasAttachment;
    row.message = entry.message;
    row.authorId = entry.authorId;
    row.lastReplyAt = entry.lastReplyAt;
    row.lastViewedAt = entry.lastViewedAt;
    return row;
}

} // namespace

void FollowingModel::resolveNewFollows()
{
    if (!tree_ || !backend_ || tree_->teams.isEmpty() || !recentCursor_ || recentCursor_->teams.isEmpty())
        return;
    // A new subscription to an old read root may never reach the first page.
    // Resolve it once, only after the ordinary snapshot has had a chance.
    const auto pending = tree_->newFollows;
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        if (tree_->resolving.contains(it.key()) || (!it.value().isEmpty() && !tree_->teams.contains(it.value())))
            continue;
        const QString team = it.value().isEmpty() ? recentCursor_->teams.first() : it.value();
        const QString id = it.key();
        tree_->resolving.insert(id);
        ThreadFollowService::instance(*backend_).queryThread(team, id,
            [guard = QPointer<FollowingModel>(this), id, team, activation = QPointer<QObject>(&tree_->events)](
                const ThreadFollowService::ThreadState& state) {
                if (!guard || !activation
                    || !guard->tree_->resolving.remove(id) || !guard->tree_->newFollows.remove(id)) return;
                if (!state.available || state.verifiedActivity < guard->tree_->since)
                    return;
                Summary row;
                row.id = id;
                row.teamId = team;
                row.channelId = state.post.value("channel_id").toString();
                if (row.channelId.isEmpty()) return;
                row.authorId = state.post.value("user_id").toString();
                row.hasAttachment = ThreadFollowService::hasAttachment(state.post);
                row.message = state.post.value("message").toString();
                row.lastReplyAt = state.verifiedActivity;
                guard->rememberTreeRow(row);
                emit guard->treeHistoryChanged({row.channelId}, false);
            });
    }
}

const QHash<QString, FollowingModel::Summary>& FollowingModel::treeHistory() const
{
    static const QHash<QString, Summary> empty;
    return tree_ ? tree_->history : empty;
}

QSet<QString> FollowingModel::threadChannels(bool includeHistory) const
{
    if (!tree_) return {};
    QSet<QString> channels(tree_->byChannel.keyBegin(), tree_->byChannel.keyEnd());
    if (includeHistory)
        channels.unite(QSet<QString>(tree_->historyByChannel.keyBegin(), tree_->historyByChannel.keyEnd()));
    return channels;
}

QVector<int> FollowingModel::threadIndexes(const QString& channel) const
{
    return tree_ ? tree_->byChannel.value(channel) : QVector<int>{};
}

QSet<QString> FollowingModel::historyIds(const QString& channel) const
{
    return tree_ ? tree_->historyByChannel.value(channel) : QSet<QString>{};
}

void FollowingModel::rememberTreeRow(const Summary& row)
{
    if (row.id.isEmpty() || row.channelId.isEmpty()) return;
    tree_->history.insert(row.id, row);
    tree_->historyByChannel[row.channelId].insert(row.id);
    tree_->stale.remove(row.id);
}

QString FollowingModel::takeTreeRow(const QString& id)
{
    tree_->stale.remove(id);
    const auto row = tree_->history.take(id);
    if (row.channelId.isEmpty()) return {};
    auto& ids = tree_->historyByChannel[row.channelId];
    ids.remove(id);
    if (ids.isEmpty()) tree_->historyByChannel.remove(row.channelId);
    return row.channelId;
}

void FollowingModel::forgetTreeRow(const QString& id)
{
    const auto channel = takeTreeRow(id);
    if (!channel.isEmpty()) emit treeHistoryChanged({channel}, false);
}

void FollowingModel::pruneTreeHistory(quint64 since)
{
    if (!tree_ || !tree_->since || since <= tree_->lastPrunedSince + 60000) return;
    tree_->lastPrunedSince = since;
    QSet<QString> removed;
    QStringList expired;
    for (const auto& row : std::as_const(tree_->history))
        if (row.lastReplyAt < since) expired.append(row.id);
    for (const auto& id : std::as_const(expired)) removed.insert(takeTreeRow(id));
    if (removed.isEmpty()) return;
    tree_->since = since;
    // Reuse retained pages if the user later extends the time window.
    trimPages();
    tree_->cursor.reset();
    tree_->coveredSince.clear();
    emit treeHistoryChanged(removed, false);
}

void FollowingModel::requestTreeHistory(QSet<QString> teams, quint64 since)
{
    if (!tree_) return;
    if (teams.isEmpty()) {
        tree_->teams.clear();
        tree_->failed = false;
        return;
    }
    pruneTreeHistory(since);
    if (!tree_ || tree_->failed) return;
    if (!tree_->since || since < tree_->lastPrunedSince) tree_->lastPrunedSince = since;
    if (!tree_->since) {
        // Preserve recent roots if a later snapshot pushes them off its first page.
        for (const auto& entry : std::as_const(entries_)) {
            if (!entry.isThread() || entry.synthetic || entry.lastReplyAt < since
                || manuallyUnread(entry.channelId, entry.threadId))
                continue;
            rememberTreeRow(historySummary(entry));
        }
    }
    tree_->teams = std::move(teams);
    tree_->since = since;
    if (!threadSnapshotDirty_ && !threadRefreshInFlight_) resolveNewFollows();
    if (!tree_->cursor && recentCursor_)
        tree_->cursor = std::make_shared<ThreadFollowService::FollowingCursor>(*recentCursor_);
    continueTreeHistory();
}

void FollowingModel::continueTreeHistory()
{
    if (!tree_ || !backend_ || !tree_->cursor || tree_->pending || tree_->teams.isEmpty() || tree_->failed)
        return;
    QSet<QString> removed;
    // Keep the full team order so direct conversations belong to exactly one team.
    for (const auto& team : std::as_const(tree_->cursor->teams)) {
        if (!tree_->teams.contains(team) && team != tree_->cursor->teams.first())
            continue;
        const auto before = tree_->cursor->before.value(team);
        const auto oldest = tree_->cursor->oldest.value(team);
        if (before.isEmpty() || (oldest && oldest < tree_->since)
            || tree_->coveredSince.value(team, std::numeric_limits<quint64>::max()) <= tree_->since) {
            const auto stale = tree_->stale;
            for (const auto& id : stale) {
                const auto row = tree_->history.constFind(id);
                if (row != tree_->history.cend() && row->teamId == team)
                    removed.insert(takeTreeRow(id));
            }
            continue;
        }
        auto page = std::make_shared<ThreadFollowService::FollowingCursor>();
        page->teams = tree_->cursor->teams;
        page->before.insert(team, before);
        page->since = tree_->since;
        tree_->pending = page;
        readHistoryPage(page, team,
            [guard = QPointer<FollowingModel>(this), page, team, oldest](
                bool ok, QVector<Summary> rows) {
                if (!guard || !guard->tree_ || page != guard->tree_->pending) return;
                guard->tree_->pending.reset();
                if (!guard->tree_->cursor || page->since < guard->tree_->lastPrunedSince) {
                    guard->continueTreeHistory();
                    return;
                }
                const auto tail = page->oldest.value(team);
                if (!ok || (page->before.contains(team) && (!tail || (oldest && tail >= oldest)))) {
                    guard->tree_->failed = true;
                    guard->tree_->teams.clear();
                    emit guard->treeHistoryChanged({}, true);
                    return;
                }
                // Keep the last in-window cursor even on a short page. A longer
                // history setting can continue there without downloading it again.
                if (!page->before.contains(team))
                    guard->tree_->coveredSince.insert(team, page->since);
                for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
                    if (it->lastReplyAt < page->since) continue;
                    guard->tree_->cursor->before.insert(team, it->id);
                    guard->tree_->cursor->oldest.insert(team, it->lastReplyAt);
                    break;
                }
                if (tail && tail < page->since)
                    guard->tree_->coveredSince.insert(team, page->since);
                QSet<QString> changedChannels;
                for (const auto& row : std::as_const(rows)) {
                    if (page->ignored.contains(row.id) || row.channelId.isEmpty()
                        || row.lastReplyAt < guard->tree_->since) continue;
                    guard->rememberTreeRow(row);
                    changedChannels.insert(row.channelId);
                }
                if (!changedChannels.isEmpty())
                    emit guard->treeHistoryChanged(changedChannels, false);
                if (guard) guard->continueTreeHistory();
            });
        break;
    }
    if (!removed.isEmpty()) {
        trimPages();
        emit treeHistoryChanged(removed, false);
    }
}

void FollowingModel::resetPages()
{
    reads_.clear();
    pages_.clear();
    pendingPage_.reset();
    olderCursor_.reset();
    if (tree_) tree_->pending.reset();
}

void FollowingModel::trimPages()
{
    for (auto it = pages_.begin(); it != pages_.end();) {
        const auto& ids = it->ids;
        if (std::any_of(ids.cbegin(), ids.cend(), [this](const QString& id) {
                return !treeHistory().contains(id) && !olderThreads_.contains(id);
            }))
            it = pages_.erase(it);
        else
            ++it;
    }
}

void FollowingModel::readHistoryPage(const Cursor& cursor, const QString& team, PageCallback done)
{
    // Preserve the team order: only the first team includes direct conversations.
    const PageKey key{team, cursor->before.value(team)};
    const auto deliver = [this, cursor, team, done = std::move(done)](
        bool ok, const HistoryPage& page, const QVector<Summary>& rows) {
        if (cursor != pendingPage_ && (!tree_ || cursor != tree_->pending)) return;
        if (ok) {
            // A short bounded page proves exhaustion only down to its cutoff.
            if (!cursor->since && rows.size() > ThreadFollowService::FollowingThreadsPerPage) {
                const int count = ThreadFollowService::FollowingThreadsPerPage;
                const auto& last = rows.at(count - 1);
                auto rest = page;
                rest.ids = page.ids.mid(count);
                if (tree_ && !rest.ids.isEmpty()) pages_.insert({team, last.id}, rest);
                cursor->before.insert(team, last.id);
                cursor->oldest.insert(team, last.lastReplyAt);
                done(true, rows.mid(0, count));
                return;
            }
            QString next = page.next;
            if (next.isEmpty() && page.since > cursor->since && !page.ids.isEmpty())
                next = page.ids.last();
            if (next.isEmpty() || next == cursor->before.value(team)) cursor->before.remove(team);
            else cursor->before.insert(team, next);
            cursor->oldest.insert(team, page.oldest);
        }
        done(ok, rows);
    };
    auto pending = reads_.find(key);
    if (pending != reads_.end()) {
        pending->waiters.append(deliver);
        return;
    }
    const auto cached = pages_.constFind(key);
    if (cached != pages_.cend()) {
        QVector<Summary> rows;
        for (const auto& id : cached->ids) {
            const auto row = treeHistory().constFind(id);
            if (row != treeHistory().cend()) rows.append(*row);
            else if (const auto entry = olderThreads_.constFind(id); entry != olderThreads_.cend())
                rows.append(historySummary(*entry));
            else break;
        }
        if (rows.size() == cached->ids.size()) {
            const auto page = *cached;
            QTimer::singleShot(0, this, [deliver, page, rows] { deliver(true, page, rows); });
            return;
        }
    }
    auto request = std::make_shared<ThreadFollowService::FollowingCursor>();
    request->teams = cursor->teams;
    request->before.insert(team, key.second);
    request->since = cursor->since;
    reads_.insert(key, PendingRead{request, {deliver}});
    ThreadFollowService::instance(*backend_).queryOlderThreads(request,
        [guard = QPointer<FollowingModel>(this), request, key](bool ok, QVector<Summary> rows) {
            if (!guard || guard->reads_.value(key).cursor != request) return;
            const auto completed = guard->reads_.take(key);
            HistoryPage page;
            page.since = request->since;
            page.next = request->before.value(key.first);
            page.oldest = request->oldest.value(key.first);
            for (const auto& row : std::as_const(rows)) page.ids.append(row.id);
            if (ok && !page.ids.isEmpty() && page.ids.last() != key.second
                && guard->tree_ && (guard->tree_->pending || guard->pendingPage_))
                guard->pages_.insert(key, page);
            for (const auto& notify : completed.waiters) {
                if (!guard) return;
                notify(ok, page, rows);
            }
        });
}

void FollowingModel::clearOlderThreads()
{
    pendingPage_.reset();
    olderCursor_.reset();
    olderThreads_.clear();
    trimPages();
}

void FollowingModel::loadOlderThreads()
{
    const auto cursor = olderCursor_ ? olderCursor_ : recentCursor_;
    if (!backend_ || pendingPage_ || !cursor || cursor->before.isEmpty())
        return;

    // Advance a copy so a failed multi-team page can be retried in full.
    pendingPage_ = std::make_shared<ThreadFollowService::FollowingCursor>(*cursor);
    if (tree_) {
        readActivityPage(pendingPage_, 0, {});
        return;
    }
    // Without a tree consumer, Activity uses the original multi-team request.
    ThreadFollowService::instance(*backend_).queryOlderThreads(pendingPage_,
        [guard = QPointer<FollowingModel>(this), page = pendingPage_](bool ok, QVector<Summary> rows) {
            if (!guard || guard->pendingPage_ != page) return;
            if (!ok) { guard->pendingPage_.reset(); return; }
            guard->finishActivityPage(page, std::move(rows));
        });
}

void FollowingModel::readActivityPage(Cursor page, int index, QVector<Summary> threads)
{
    while (index < page->teams.size() && !page->before.contains(page->teams.at(index))) ++index;
    if (index < page->teams.size()) {
        readHistoryPage(page, page->teams.at(index),
            [this, page, index, threads = std::move(threads)](bool ok, QVector<Summary> rows) mutable {
                if (pendingPage_ != page) return;
                if (!ok) { pendingPage_.reset(); return; }
                threads += rows;
                readActivityPage(page, index + 1, std::move(threads));
            });
        return;
    }
    finishActivityPage(page, std::move(threads));
}

void FollowingModel::finishActivityPage(const Cursor& page, QVector<Summary> threads)
{
    pendingPage_.reset();
    olderCursor_ = page;
    const QPointer<FollowingModel> guard(this);
    QSet<QString> changedChannels;
    for (const auto& thread : std::as_const(threads)) {
        if (page->ignored.contains(thread.id) || thread.channelId.isEmpty() || thread.id.isEmpty())
            continue;
        if (tree_ && tree_->since && thread.lastReplyAt >= tree_->since
            && !tree_->history.contains(thread.id)) {
            rememberTreeRow(thread);
            changedChannels.insert(thread.channelId);
        }
        Entry entry;
        entry.kind = Kind::Thread;
        entry.threadId = thread.id;
        entry.channelId = thread.channelId;
        entry.teamId = thread.teamId;
        entry.authorId = thread.authorId;
        entry.message = thread.message;
        entry.hasAttachment = thread.hasAttachment;
        entry.lastReplyAt = thread.lastReplyAt;
        entry.lastViewedAt = thread.lastViewedAt;
        entry.resumeState = ResumeState::AtEnd;
        olderThreads_.insert(thread.id, std::move(entry));
    }
    if (!changedChannels.isEmpty())
        emit treeHistoryChanged(changedChannels, false);
    if (guard) emit guard->changed({});
}

} // namespace Mattermost
