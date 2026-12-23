// SPDX-License-Identifier: MIT
#pragma once
#include "IndexedPostSource.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "options/MLOptions.h"
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <algorithm>
#include <deque>
#include <set>
#include <functional>
#include <utility>

namespace Mattermost {

// Display coordinates are dense. Mixed cursors are independent of display order.
class LatestResponsePostSource final : public IndexedPostSource {
    struct Entry {
        quint64 activity = 0;
        quint64 created = 0;
        QString witness;
    };
    PostRepository& repository;
    QHash<QString, Entry> entries;

    std::deque<QString> rows;
    int base = 0; // Stable deque coordinates keep prepends proportional to the new batch.
    QHash<QString, int> positions;
    // Only direct root records from mixed pages establish chronological coverage.
    using Cursor = std::pair<quint64, QString>;
    std::set<Cursor> chronological;
    QString newest;
    int budget = 0;
    bool exhausted = false, recovering = false, recoverAgain = false;
    using Page = PostRepository::Page;
    using Activity = PostRepository::ActivityPage;
    QSet<QString> dirty, loading, queued;
    struct Demand {
        int first, last;
        QSet<QString> missing;
    };
    QVector<Demand> requests;
    static constexpr int MixedPageSize = 100;
    static constexpr int StarterTarget = 30;
    std::function<bool(const BackendPost&)> visible;
    QString pageCursor;
    QSet<QString> readyStarters, missingStarters;
    QTimer reorder, save;
    QString oldest;
    bool validated = false;
    bool awaitingValidation = false;
    QSet<QString> deferredLookups;

    bool less(const QString& a, const QString& b) const {
        const auto x = entries.value(a);
        const auto y = entries.value(b);
        if (x.activity != y.activity)
            return x.activity < y.activity;
        if (x.created != y.created)
            return x.created < y.created;
        return a < b;
    }
    void indexFrom(int first) {
        for (int i = first; i < itemCount(); ++i)
            positions[rows.at(i)] = base + i;
    }
    void publishInsertion(int first, int count) {
        emit itemsInserted(first, count);
        const int end = first + count;
        for (int i = first; i < end;) {
            if (!isAvailable(i)) {
                ++i;
                continue;
            }
            const int start = i++;
            while (i < end && isAvailable(i))
                ++i;
            emit rangeAvailable(start, i - 1);
        }
    }
    void insert(const QString& id) {
        const int i = std::lower_bound(rows.cbegin(), rows.cend(), id,
                                       [this](const QString& a, const QString& b) { return less(a, b); }) -
                      rows.cbegin();
        rows.insert(rows.begin() + i, id);
        indexFrom(i);
        publishInsertion(i, 1);
    }
    void flush(bool live = false) {
        if (!recoveryRequested() || dirty.isEmpty() || reorder.isActive())
            return;
        if (dirty.size() == 1) {
            const auto id = *dirty.cbegin();
            const int i = indexOfPost(id);
            if (i >= 0 && (i == 0 || !less(id, rows.at(i - 1))) &&
                (i + 1 == itemCount() || !less(rows.at(i + 1), id))) {
                dirty.clear();
                save.start();
                return;
            }
        }
        const auto old = rows;
        QStringList changed;
        for (const auto& id : std::as_const(dirty))
            if (entries.contains(id))
                changed.append(id);
        const auto cmp = [this](const QString& a, const QString& b) { return less(a, b); };
        std::sort(changed.begin(), changed.end(), cmp);
        rows.clear();
        for (const auto& id : old)
            if (!dirty.contains(id))
                rows.push_back(id);
        dirty.clear();
        const int split = itemCount();
        rows.insert(rows.end(), changed.begin(), changed.end());
        std::inplace_merge(rows.begin(), rows.begin() + split, rows.end(), cmp);
        int first = 0, last = itemCount() - 1;
        while (first <= last && old.at(first) == rows.at(first))
            ++first;
        while (last >= first && old.at(last) == rows.at(last))
            --last;
        if (first <= last) {
            indexFrom(first);
            if (live) {
                const int ms = std::clamp(MLOptions::instance()->value<int>(ReorderKey, 1000), 0, 60000);
                if (ms)
                    reorder.start(ms);
            }
            mappingChanged(first, last);
        }
        save.start();
    }
    void trackStarter(const QString& id, const BackendPost* root) {
        if (!root)
            missingStarters.insert(id);
        else if (!visible || visible(*root))
            readyStarters.insert(id);
    }

    void ingest(const QStringList& ids, bool confirmed, const Activity* history = nullptr,
                bool live = false) {
        QStringList added;
        QSet<QString> confirmedRows;
        for (auto it = ids.crbegin(); it != ids.crend(); ++it) {
            const QString key = *it;
            const auto* post = channel.postIdToPost.value(key);
            if (!history && !post)
                continue;
            const auto parent = history ? history->roots.value(key) : post->root_id;
            if (post && (post->isDeleted || post->delete_at))
                continue;
            const auto id = parent.isEmpty() ? key : parent;
            const auto* root = channel.postIdToPost.value(id);
            if (root && (root->isDeleted || root->delete_at))
                continue;
            // Visibility affects read adjacency, never the transport cursor.
            const bool covered = confirmed && parent.isEmpty() && root &&
                                 (!visible || visible(*root)) &&
                                 chronological.emplace(root->create_at, id).second;
            const quint64 at =
                std::max<quint64>(history ? history->createAtById.value(key) : post->create_at,
                                  root ? root->last_reply_at : 0);
            const bool fresh = !entries.contains(id);
            auto& e = entries[id];
            const auto created = e.created;
            if (root)
                e.created = root->create_at;
            if (confirmed && (covered || e.witness.isEmpty()) && indexOfPost(id) >= 0)
                confirmedRows.insert(id);
            if (confirmed && (e.witness.isEmpty() || at > e.activity ||
                              (!parent.isEmpty() && at == e.activity && e.witness == id)))
                e.witness = key;
            if (fresh) {
                added.append(id);
                if (history)
                    trackStarter(id, root);
            } else if (at > e.activity || created != e.created)
                dirty.insert(id);
            e.activity = std::max(at, e.activity);
        }
        // Publish the usual history prepend as one edit. In particular, finish
        // choosing the mixed cursor before any synchronous viewport demand.
        if (!added.isEmpty()) {
            std::sort(added.begin(), added.end(),
                      [this](const QString& a, const QString& b) { return less(a, b); });
            const int count = added.size();
            // During a live cooldown, only the clean subsequence must
            // remain sorted. A history prepend need not wait for the timer.
            const auto clean = std::find_if(rows.cbegin(), rows.cend(),
                                            [this](const QString& id) { return !dirty.contains(id); });
            if (rows.empty() || (clean != rows.cend() && less(added.last(), *clean))) {

                base -= count;
                rows.insert(rows.begin(), added.begin(), added.end());
                for (int i = 0; i < count; ++i)
                    positions[rows[i]] = base + i;
                publishInsertion(0, count);
            } else if (dirty.isEmpty()) {
                for (const auto& id : std::as_const(added))
                    insert(id);
            } else {
                const int start = itemCount();
                rows.insert(rows.end(), added.begin(), added.end());
                for (const auto& id : std::as_const(added))
                    dirty.insert(id);
                indexFrom(start);
                publishInsertion(start, count);
            }
        }
        flush(live);
        // An unchanged cached slot may now participate in read tracking.
        for (const auto& id : std::as_const(confirmedRows)) {
            const int i = indexOfPost(id);
            if (i >= 0 && isAvailable(i))
                emit rangeAvailable(i, i);
        }
        if (validated && recoveryRequested() && dirty.isEmpty())
            save.start();
    }
    void persist() {
        if (!channelGuard || !validated || rows.empty() || !dirty.isEmpty() || !recoveryRequested())
            return;
        QJsonArray items;
        for (int i = std::max(0, int(rows.size()) - LatestResponseCacheWindowSize); i < itemCount(); ++i) {
            const auto& id = rows.at(i);
            items.append(QJsonArray{id, double(entries.value(id).activity)});
        }
        const auto edge = entries.value(rows.back()).activity;
        if (edge && edge == channel.last_post_at)
            repository.activityWindow(channel.id, {{"edge", double(edge)}, {"items", items}});
    }
    void retireRoot(const QString& id) {
        const int i = indexOfPost(id);
        if (i < 0)
            return;
        deferredLookups.remove(id);
        rows.erase(rows.begin() + i);
        readyStarters.remove(id);
        missingStarters.remove(id);
        entries.remove(id);
        positions.remove(id);
        dirty.remove(id);
        indexFrom(i);
        emit itemsRemoved(i, 1);
        save.start();
    }
    void finishLookup(const QString& id) {
        loading.remove(id);
        QVector<QPair<int, int>> completed;
        for (int i = requests.size() - 1; i >= 0; --i) {
            auto& request = requests[i];
            if (request.missing.remove(id) && request.missing.isEmpty()) {
                completed.append(qMakePair(request.first, request.last));
                requests.removeAt(i);
            }
        }
        for (const auto& range : std::as_const(completed))
            emit rangeRequestFinished(range.first, range.second);
    }
    void pump() {
        while (channelGuard && recoveryRequested() && loading.size() < 4 && !queued.isEmpty()) {
            const QString id = *queued.cbegin();
            queued.remove(id);
            if (!entries.contains(id) || channel.postIdToPost.contains(id)) {
                finishLookup(id);
                continue;
            }
            loading.insert(id);
            QPointer<LatestResponsePostSource> guard(this);
            repository.loadPost(
                id,
                [guard, id](const PostRepository::PostResult& r) {
                    if (!guard)
                        return;
                    const auto done = [guard, id](const PostRepository::PostResult&) {
                        if (!guard)
                            return;
                        guard->finishLookup(id);
                        guard->pump();
                    };
                    if (!r.success && !guard->validated && guard->entries.contains(id)) {
                        guard->deferredLookups.insert(id);
                    } else if (!r.success && guard->recoveryRequested() && guard->validated &&
                               guard->repository.online() && guard->entries.contains(id)) {
                        guard->repository.loadPost(id, done);
                        return;
                    }
                    done(r);
                },
                true);
        }
    }

  public:
    LatestResponsePostSource(PostRepository& repo, BackendChannel& c,
                             std::function<bool(const BackendPost&)> predicate = {})
        : IndexedPostSource(c), repository(repo), visible(std::move(predicate)) {
        bindTypingContext({});
        reorder.setSingleShot(true);
        save.setSingleShot(true);
        save.setInterval(150);
        connect(&save, &QTimer::timeout, this, &LatestResponsePostSource::persist);
        connect(&reorder, &QTimer::timeout, this, [this] { flush(true); });

        connect(&repo, &PostRepository::timelineRecoveryRequested, this,
                &AbstractPostSource::requestRecovery);
        connect(this, &AbstractPostSource::recoveryDemandChanged, this, [this](bool active) {
            if (active) {
                flush();
                pump();
            } else
                reorder.stop();
        });
        connect(&c, &BackendChannel::onNewPost, this, [this](BackendPost& p) {
            // A leased thread can still deliver live posts during a gap.
            // Show them now, but only mixed history can bridge that gap.
            const bool continuous = recoveryRequested() && !recoveryPending() &&
                                    !recovering && !awaitingValidation;
            if (!continuous) {
                if (recovering)
                    recoverAgain = true;
                else
                    requestRecovery();
            } else if (validated && !newest.isEmpty()) {
                newest = p.id;
            }
            ingest({p.id}, continuous, nullptr, true);
        });
        connect(&repo, &PostRepository::channelPostObserved, this,
                [this](BackendChannel& c, const BackendPost& p) {
                    if (&c == channelGuard && !c.postIdToPost.contains(p.id))
                        requestRecovery();
                });
        QTimer::singleShot(0, this, [this] {
            if (!channelGuard)
                return;
            repository.loadCachedChannelTail(
                channel, InlineCacheWindowSize,
                [g = QPointer<LatestResponsePostSource>(this)](const Page& page) {
                    if (!g || !g->channelGuard)
                        return;
                    auto* tail = g->channel.postIdToPost.value(page.postIds.value(page.postIds.size() - 1));
                    if (!g->validated && tail && tail->create_at == g->channel.last_post_at)
                        g->ingest(page.postIds, false);
                    g->requestRecovery();
                },
                ChannelHistoryMode::Inline);
        });
        connect(&channel, &BackendChannel::onPostBodyAvailabilityChanged, this,
                [this](const QString& id, bool available) {
                    int i = indexOfPost(id);
                    if (i >= 0) {
                        if (available) {
                            const auto* post = postAt(i);
                            if (missingStarters.remove(id))
                                trackStarter(id, post);
                            if (post && !post->isDeleted && !post->delete_at) {
                                auto& entry = entries[id];
                                const auto at = std::max(post->create_at, post->last_reply_at);
                                if (entry.created != post->create_at || at > entry.activity) {
                                    entry.created = post->create_at;
                                    entry.activity = std::max<quint64>(entry.activity, at);
                                    dirty.insert(id);
                                    flush(true);
                                }
                            }
                        } else if (readyStarters.remove(id)) {
                            missingStarters.insert(id);
                        }
                    }
                });
        // A recovered reply time changes activity without adding a mixed-history
        // row.
        connect(&channel, &BackendChannel::onThreadSummaryChanged, this, [this](BackendPost& root) {
            auto it = entries.find(root.id);
            if (it == entries.end() || root.isDeleted || root.last_reply_at <= it->activity)
                return;
            it->activity = root.last_reply_at;
            dirty.insert(root.id);
            flush(true);
        });
        connect(&channel, &BackendChannel::onPostDeleted, this, [this](const QString& id) {
            if (auto it = entries.constFind(id); it != entries.cend())
                chronological.erase(Cursor{it->created, id});
            if (newest == id)
                newest.clear();
            int i = indexOfPost(id);
            auto* p = channel.postIdToPost.value(id);
            if (i < 0) {
                QString rootId = p ? p->root_id : QString();
                if (!p) {
                    for (auto it = entries.cbegin(); it != entries.cend(); ++it)
                        if (it->witness == id) {
                            rootId = it.key();
                            break;
                        }
                }
                if (rootId.isEmpty() || !entries.contains(rootId))
                    return;
                auto& entry = entries[rootId];
                if (entry.witness != id && (!p || entry.activity != p->create_at))
                    return;
                entry.activity = entry.created;
                entry.witness = rootId;
                for (const auto& replyId : channel.replyIds(rootId)) {
                    const auto* reply = channel.postIdToPost.value(replyId);
                    if (reply && replyId != id && !reply->isDeleted && reply->create_at > entry.activity) {
                        entry.activity = reply->create_at;
                        entry.witness = replyId;
                    }
                }
                dirty.insert(rootId);
                flush(true);
                if (recoveryRequested() && repository.online())
                    repository.loadThreadSearchPage(channel, rootId, {}, 0, 1,
                                                    [g = QPointer<LatestResponsePostSource>(this), rootId,
                                                     id](const PostRepository::ThreadSearchPage& page) {
                                                        if (!g || !g->channelGuard || !page.success ||
                                                            !g->entries.contains(rootId))
                                                            return;
                                                        auto& e = g->entries[rootId];
                                                        for (const auto& key : page.postIds) {
                                                            const auto at = page.createAtById.value(key);
                                                            if (key != id && page.messages.contains(key) && at > e.activity) {
                                                                e.activity = at;
                                                                e.witness = key;
                                                                g->dirty.insert(rootId);
                                                            }
                                                        }
                                                        g->flush(true);
                                                    });
                return;
            }
            if (p && !p->isOwnPost()) {
                // A resident tombstone keeps its slot, but cannot advance reads.
                entries[id].witness.clear();
                return;
            }
            retireRoot(id);
        });
        connect(&channel, &BackendChannel::onDeletedPostBodyEvicted, this,
                &LatestResponsePostSource::retireRoot);
        QPointer<LatestResponsePostSource> guard(this);
        repo.activityWindow(c.id, {}, [guard](QJsonObject data) {
            if (!guard || !guard->channelGuard || guard->validated || !guard->dirty.isEmpty() ||
                !guard->channel.last_post_at ||
                data.value("edge").toVariant().toULongLong() != guard->channel.last_post_at)
                return;
            const auto items = data.value("items").toArray();
            if (items.size() > LatestResponseCacheWindowSize)
                return;
            for (const auto& item : items) {
                const auto pair = item.toArray();
                const auto id = pair.at(0).toString();
                if (pair.size() != 2 || !pair.at(1).isDouble() || pair.at(1).toDouble() <= 0 ||
                    pair.at(1).toDouble() > data.value("edge").toDouble() || id.isEmpty() ||
                    guard->entries.contains(id))
                    continue;
                const auto* root = guard->channel.postIdToPost.value(id);
                if (root && (root->isDeleted || root->delete_at))
                    continue;
                auto& entry = guard->entries[id];
                entry.activity = pair.at(1).toVariant().toULongLong();
                if (root) {
                    entry.created = root->create_at;
                    entry.activity = std::max<quint64>(entry.activity, root->last_reply_at);
                }
                guard->insert(id);
            }
        });
    }

    int itemCount() const override { return int(rows.size()); }
    QString postIdAt(int i) const override { return i >= 0 && i < itemCount() ? rows[i] : QString(); }
    int indexOfPost(const QString& id) const override { return positions.value(id, base - 1) - base; }
    QVector<int> availableIndices() const override { return AbstractPostSource::availableIndices(); }
    bool isAvailable(int i) const override {
        return channelGuard && channel.postIdToPost.contains(postIdAt(i));
    }
    BackendPost* postAt(int i) const override {
        return channelGuard ? channel.postIdToPost.value(postIdAt(i)) : nullptr;
    }
    bool isPostPositionAuthoritative(const QString& id) const override {
        return !entries.value(id).witness.isEmpty();
    }
    bool isNewestRoot(quint64 at, const QString& id) const {
        return channelGuard && at && at == channel.last_root_post_at && !chronological.empty() &&
               *chronological.rbegin() == Cursor{at, id};
    }
    QString nextRoot(quint64 at, const QString& id) const {
        auto it = chronological.find({at, id});
        if (it == chronological.end() || ++it == chronological.end() || it->first <= at)
            return {};
        return it->second;
    }

    quint64 remainingRoots(quint64 count, quint64 viewed, quint64 at, const QString& id,
                           const QHash<QString, quint64>& read) const {
        const Cursor cursor{at, id};
        auto it = chronological.find(cursor);
        if (viewed && it != chronological.end()) {
            while (count && it->first > viewed) {
                const auto* post = channel.postIdToPost.value(it->second);
                if (!post)
                    break;
                if (!post->isDeleted && !post->isOwnPost() && !read.contains(it->second))
                    --count;
                if (it == chronological.begin())
                    break;
                --it;
            }
        }
        for (auto r = read.cbegin(); count && r != read.cend(); ++r)
            if (r.value() > viewed)
                --count;
        return count;
    }

    QString firstRemainingRoot(quint64 count, quint64 at, const QString& id,
                               const QHash<QString, quint64>& read) const {
        QString first;
        const Cursor cursor{at, id};
        for (auto it = chronological.rbegin(); count && it != chronological.rend() && *it > cursor;
             ++it) {
            const auto* post = channel.postIdToPost.value(it->second);
            if (post && post->isOwnPost())
                continue;
            --count;
            if (!read.contains(it->second))
                first = it->second;
        }
        return first;
    }

    int ensurePostIndex(const QString& id) override { return indexOfPost(id); }
    bool adoptNavigationContext(const QString& id, const QStringList& ids, bool, bool) override {
        ingest(ids, false);
        return indexOfPost(id) >= 0;
    }
    void resyncAfterReconnect() override {
        if (recovering) {
            recoverAgain = true;
            return;
        }
        if (!channelGuard || !repository.online())
            return;
        recovering = true;
        awaitingValidation = true;
        recover(newest);
    }
  private:
    void recover(const QString& cursor) {
        auto done = [g = QPointer<LatestResponsePostSource>(this), cursor](const Page& page) {
            if (!g || !g->channelGuard)
                return;
            g->recovering = false;
            if (g->recoverAgain) {
                g->recoverAgain = false;
                g->requestRecovery();
            }
            if (!page.success) {
                // A deleted cursor can no longer be used. Try page zero once.
                if (!cursor.isEmpty() && g->recoveryRequested() && g->repository.online()) {
                    g->recovering = true;
                    g->recover({});
                }
                return;
            }
            if (cursor.isEmpty()) {
                g->validated = true;
                g->awaitingValidation = false;
            }
            if (!page.postIds.isEmpty()) {
                // A replacement tail without overlap cannot bridge the old window.
                if (cursor.isEmpty() && !g->oldest.isEmpty() && !page.postIds.contains(g->newest)) {
                    g->chronological.clear();
                    g->oldest.clear();
                }
                if (g->oldest.isEmpty()) {
                    g->oldest = page.postIds.first();
                    g->exhausted = page.hasNextKnown && !page.hasNext;
                }
                g->newest = page.postIds.last();
                g->ingest(page.postIds, true);
                if (!cursor.isEmpty() && page.postIds.size() == 10 && cursor != g->newest &&
                    g->recoveryRequested()) {
                    g->recovering = true;
                    g->recover(g->newest);
                    return;
                }
            }
            if (cursor.isEmpty() && !g->deferredLookups.isEmpty()) {
                g->queued.unite(g->deferredLookups);
                g->deferredLookups.clear();
                g->pump();
            }
            if (!cursor.isEmpty() && g->recoveryRequested()) {
                g->recovering = true;
                g->recover({});
            }
        };
        if (cursor.isEmpty())
            repository.loadChannelPage(channel, 0, 10, done, ChannelHistoryMode::Inline);
        else
            repository.loadChannelAfter(channel, cursor, 10, done, ChannelHistoryMode::Inline);
    }
  public:
    void requestRange(int a, int b, RequestReason, quint64) override {
        Demand demand{a, b, {}};
        for (int i = std::max(a, 0); i <= b && i < itemCount(); ++i) {
            if (isAvailable(i))
                continue;
            const auto& id = rows.at(i);
            demand.missing.insert(id);
            if (!loading.contains(id))
                queued.insert(id);
        }
        if (demand.missing.isEmpty()) {
            emit rangeRequestFinished(a, b);
            return;
        }
        requests.append(std::move(demand));
        pump();
    }
    bool canRequestBeforeFirst() const override {

        return channelGuard && recoveryRequested() && !oldest.isEmpty() && !exhausted &&
               pageCursor.isEmpty();
    }
    void requestBeforeFirst(RequestReason, quint64) override {
        if (!canRequestBeforeFirst()) {
            emit beforeFirstRequestFinished();
            return;
        }
        budget = 5;
        fetchEarlier();
    }

  private:
    void finishEarlier() {
        pageCursor.clear();
        readyStarters.clear();
        missingStarters.clear();
        emit beforeFirstRequestFinished();
    }

    void fetchEarlier() {
        if (!channelGuard || !recoveryRequested() || exhausted || budget <= 0 ||
            readyStarters.size() >= StarterTarget) {
            finishEarlier();
            return;
        }
        // Pending starter lookups can stall independently of channel history.
        // Only resident, visible starters satisfy the target.
        --budget;
        pageCursor = oldest;
        repository.loadActivityBefore(channel, pageCursor, MixedPageSize,
                                      [g = QPointer<LatestResponsePostSource>(this)](const Activity& page) {
                                          if (!g || !g->channelGuard)
                                              return;
                                          if (g->pageCursor != g->oldest || !page.success || page.postIds.isEmpty() ||
                                              page.postIds.first() == g->pageCursor) {
                                              g->finishEarlier();
                                              return;
                                          }
                                          g->oldest = page.postIds.first();
                                          g->exhausted = page.hasNextKnown && !page.hasNext;
                                          g->ingest(page.postIds, true, &page);
                                          QTimer::singleShot(0, g.data(), [g] { g->fetchEarlier(); });
                                      });
    }
};
} // namespace Mattermost
