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
    if (!backend_ || treeTeams_.isEmpty() || !recentCursor_ || recentCursor_->teams.isEmpty())
        return;
    // A new subscription to an old read root may never reach the first page.
    // Resolve it once, only after the ordinary snapshot has had a chance.
    const auto pending = newFollows_;
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        if (resolvingFollows_.contains(it.key()) || (!it.value().isEmpty() && !treeTeams_.contains(it.value())))
            continue;
        const QString team = it.value().isEmpty() ? recentCursor_->teams.first() : it.value();
        const QString id = it.key();
        resolvingFollows_.insert(id);
        ThreadFollowService::instance(*backend_).queryThread(team, id,
            [guard = QPointer<FollowingModel>(this), id, team, generation = sessionGeneration_](
                const ThreadFollowService::ThreadState& state) {
                if (!guard || generation != guard->sessionGeneration_
                    || !guard->resolvingFollows_.remove(id) || !guard->newFollows_.remove(id)) return;
                if (!state.available || state.channelId.isEmpty() || state.verifiedActivity < guard->treeSince_)
                    return;
                Summary row;
                row.id = id;
                row.teamId = team;
                row.channelId = state.channelId;
                row.authorId = state.authorId;
                row.hasAttachment = state.hasAttachment;
                row.message = state.message;
                row.lastReplyAt = state.verifiedActivity;
                guard->rememberTreeRow(row);
                emit guard->treeHistoryChanged({row.channelId}, false);
            });
    }
}

void FollowingModel::releaseTreeHistory()
{
    treePending_.reset();
    treeCursor_.reset();
    treeHistory_.clear();
    historyByChannel_.clear();
    lastPrunedSince_ = 0;
    trimPages();
    coveredSince_.clear();
    staleTreeRows_.clear();
    newFollows_.clear();
    resolvingFollows_.clear();
    treeFailed_ = false;
    treeTeams_.clear();
    treeSince_ = 0;
}

void FollowingModel::rememberTreeRow(const Summary& row)
{
    if (row.id.isEmpty() || row.channelId.isEmpty()) return;
    treeHistory_.insert(row.id, row);
    historyByChannel_[row.channelId].insert(row.id);
    staleTreeRows_.remove(row.id);
}

QString FollowingModel::takeTreeRow(const QString& id)
{
    staleTreeRows_.remove(id);
    const auto row = treeHistory_.take(id);
    if (row.channelId.isEmpty()) return {};
    auto& ids = historyByChannel_[row.channelId];
    ids.remove(id);
    if (ids.isEmpty()) historyByChannel_.remove(row.channelId);
    return row.channelId;
}

void FollowingModel::forgetTreeRow(const QString& id)
{
    const auto channel = takeTreeRow(id);
    if (!channel.isEmpty()) emit treeHistoryChanged({channel}, false);
}

void FollowingModel::pruneTreeHistory(quint64 since)
{
    if (!treeSince_ || since <= lastPrunedSince_ + 60000) return;
    lastPrunedSince_ = since;
    QSet<QString> removed;
    QStringList expired;
    for (const auto& row : std::as_const(treeHistory_))
        if (row.lastReplyAt < since) expired.append(row.id);
    for (const auto& id : std::as_const(expired)) removed.insert(takeTreeRow(id));
    if (removed.isEmpty()) return;
    treeSince_ = since;
    // Reuse retained pages if the user later extends the time window.
    trimPages();
    treeCursor_.reset();
    coveredSince_.clear();
    emit treeHistoryChanged(removed, false);
}

void FollowingModel::requestTreeHistory(QSet<QString> teams, quint64 since)
{
    if (teams.isEmpty()) {
        treeTeams_.clear();
        treeFailed_ = false;
        return;
    }
    pruneTreeHistory(since);
    if (treeFailed_) return;
    if (!treeSince_ || since < lastPrunedSince_) lastPrunedSince_ = since;
    if (!treeSince_) {
        // Preserve recent roots if a later snapshot pushes them off its first page.
        for (const auto& entry : std::as_const(entries_)) {
            if (!entry.isThread() || entry.synthetic || entry.lastReplyAt < since
                || manuallyUnread(entry.channelId, entry.threadId))
                continue;
            rememberTreeRow(historySummary(entry));
        }
    }
    treeTeams_ = std::move(teams);
    treeSince_ = since;
    if (!threadSnapshotDirty_ && !threadRefreshInFlight_) resolveNewFollows();
    if (!treeCursor_ && recentCursor_)
        treeCursor_ = std::make_shared<ThreadFollowService::FollowingCursor>(*recentCursor_);
    continueTreeHistory();
}

void FollowingModel::continueTreeHistory()
{
    if (!backend_ || !treeCursor_ || treePending_ || treeTeams_.isEmpty() || treeFailed_)
        return;
    QSet<QString> removed;
    // Keep the full team order so direct conversations belong to exactly one team.
    for (const auto& team : std::as_const(treeCursor_->teams)) {
        if (!treeTeams_.contains(team) && team != treeCursor_->teams.first())
            continue;
        const auto before = treeCursor_->before.value(team);
        const auto oldest = treeCursor_->oldest.value(team);
        if (before.isEmpty() || (oldest && oldest < treeSince_)
            || coveredSince_.value(team, std::numeric_limits<quint64>::max()) <= treeSince_) {
            const auto stale = staleTreeRows_;
            for (const auto& id : stale) {
                const auto row = treeHistory_.constFind(id);
                if (row != treeHistory_.cend() && row->teamId == team)
                    removed.insert(takeTreeRow(id));
            }
            continue;
        }
        auto page = std::make_shared<ThreadFollowService::FollowingCursor>();
        page->teams = treeCursor_->teams;
        page->before.insert(team, before);
        page->since = treeSince_;
        treePending_ = page;
        readHistoryPage(page, team,
            [guard = QPointer<FollowingModel>(this), page, team, oldest](
                bool ok, QVector<Summary> rows) {
                if (!guard || page != guard->treePending_) return;
                guard->treePending_.reset();
                if (!guard->treeCursor_ || page->since < guard->lastPrunedSince_) {
                    guard->continueTreeHistory();
                    return;
                }
                const auto tail = page->oldest.value(team);
                if (!ok || (page->before.contains(team) && (!tail || (oldest && tail >= oldest)))) {
                    guard->treeFailed_ = true;
                    guard->treeTeams_.clear();
                    emit guard->treeHistoryChanged({}, true);
                    return;
                }
                // Keep the last in-window cursor even on a short page. A longer
                // history setting can continue there without downloading it again.
                if (!page->before.contains(team))
                    guard->coveredSince_.insert(team, page->since);
                for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
                    if (it->lastReplyAt < page->since) continue;
                    guard->treeCursor_->before.insert(team, it->id);
                    guard->treeCursor_->oldest.insert(team, it->lastReplyAt);
                    break;
                }
                if (tail && tail < page->since)
                    guard->coveredSince_.insert(team, page->since);
                QSet<QString> changedChannels;
                for (const auto& row : std::as_const(rows)) {
                    if (page->ignored.contains(row.id) || row.channelId.isEmpty()
                        || row.lastReplyAt < guard->treeSince_) continue;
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
    treePending_.reset();
}

void FollowingModel::trimPages()
{
    for (auto it = pages_.begin(); it != pages_.end();) {
        const auto& ids = it->ids;
        if (std::any_of(ids.cbegin(), ids.cend(), [this](const QString& id) {
                return !treeHistory_.contains(id) && !olderThreads_.contains(id);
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
        if (cursor != treePending_ && cursor != pendingPage_) return;
        if (ok) {
            // A short bounded page proves exhaustion only down to its cutoff.
            if (!cursor->since && rows.size() > ThreadFollowService::FollowingThreadsPerPage) {
                const int count = ThreadFollowService::FollowingThreadsPerPage;
                const auto& last = rows.at(count - 1);
                auto rest = page;
                rest.ids = page.ids.mid(count);
                if (!rest.ids.isEmpty()) pages_.insert({team, last.id}, rest);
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
            const auto row = treeHistory_.constFind(id);
            if (row != treeHistory_.cend()) rows.append(*row);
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
                && (guard->treePending_ || guard->pendingPage_))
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
    readActivityPage(pendingPage_, 0, {});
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
    pendingPage_.reset();
    olderCursor_ = page;
    const QPointer<FollowingModel> guard(this);
    QSet<QString> changedChannels;
    for (const auto& thread : std::as_const(threads)) {
        if (page->ignored.contains(thread.id) || thread.channelId.isEmpty() || thread.id.isEmpty())
            continue;
        if (treeSince_ && thread.lastReplyAt >= treeSince_
            && !treeHistory_.contains(thread.id)) {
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
