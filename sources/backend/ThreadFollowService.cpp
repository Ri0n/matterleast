/**
 * @file ThreadFollowService.cpp
 * @brief Follow/unfollow state for Mattermost CRT threads.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ThreadFollowService.h"
#include <QUrl>

#include <utility>

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>

#include "Backend.h"
#include "NetworkRequest.h"
#include "PostUnreadRequest.h"
#include "PostRepository.h"
#include "QByteArrayCreator.h"
#include "Storage.h"
#include "types/BackendChannel.h"

namespace Mattermost {
namespace {

// Match the web client's normal Followed threads page size. The full followed
// history can contain thousands of entries, so it must not be exhausted during
// an ordinary refresh. Unread-only queries are small and are intentionally
// exhausted so Attention gets an authoritative snapshot.
constexpr int FollowingThreadsPerPage = 25;
constexpr int UnreadThreadsPerPage = 100;

uint64_t verifiedActivity(const QJsonObject& object, const QString& id)
{
    const auto post = object.value("post").toObject();
    if (id.isEmpty() || object.value("id").toString() != id || post.value("id").toString() != id)
        return 0;
    const auto created = post.value("create_at").toVariant().toLongLong();
    const auto last = object.value("last_reply_at").toVariant().toLongLong();
    if (created <= 0 || (last <= 0 && object.value("reply_count").toInt(-1) != 0))
        return 0;
    return uint64_t(qMax(last, created));
}

Q_LOGGING_CATEGORY(lcFollowing, "mattermost.following", QtWarningMsg)


} // namespace

ThreadFollowService& ThreadFollowService::instance(Backend& backend)
{
    static QHash<Backend*, QPointer<ThreadFollowService>> instances;
    QPointer<ThreadFollowService>& service = instances[&backend];
    if (!service) {
        service = new ThreadFollowService(backend);
    }
    return *service;
}

ThreadFollowService::ThreadFollowService(Backend& sourceBackend)
    : QObject(&sourceBackend)
    , _backend(sourceBackend)
    , _httpConnector(&sourceBackend.networkSession())
{
    connect(&_backend, &Backend::onRealtimeRecovered, this, [this] {
        _memberships.clear();
        _snapshotRoots.clear();
        const auto pending = _lookups.keys();
        for (const auto& root : pending) resolveMembership(root, std::nullopt);
    });
    // A GET for an unfollowed thread is expected to fail because the server's
    // GetThreadForUser path only exposes following memberships. Keep those
    // expected 4xx responses local instead of surfacing them as global errors.
}

QString ThreadFollowService::threadPath(const QString& teamId, const QString& threadId) const
{
    return QStringLiteral("users/") + _backend.getLoginUser().id
        + QStringLiteral("/teams/") + teamId
        + QStringLiteral("/threads/") + threadId;
}

bool ThreadFollowService::hasAttachment(const QJsonObject& post)
{
    return !post.value("file_ids").toArray().isEmpty()
        || !post.value("metadata").toObject().value("files").toArray().isEmpty()
        || !post.value("props").toObject().value("attachments").toArray().isEmpty();
}

void ThreadFollowService::queryThread(const QString& teamId,
                                      const QString& threadId,
                                      ThreadStateCallback callback)
{
    if (teamId.isEmpty() || threadId.isEmpty() || _backend.getLoginUser().id.isEmpty()) {
        if (callback) {
            callback(ThreadState {});
        }
        return;
    }

    // This endpoint returns the current user's ThreadResponse, not merely a
    // boolean following flag. Keep its read metadata so navigation can use the
    // same last_viewed_at boundary as the Mattermost web client.
    NetworkRequest request(_backend.networkSession(), threadPath(teamId, threadId));
    _httpConnector.get(request, HttpResponseCallback(
        [threadId, callback = std::move(callback)](const QJsonDocument& doc, const QNetworkReply& reply) {
            ThreadState state;
            state.available = reply.error() == QNetworkReply::NoError && doc.isObject();
            state.notFound = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404;
            if (state.available) {
                const QJsonObject object = doc.object();
                const auto post = object.value("post").toObject();
                state.channelId = post.value("channel_id").toString();
                state.authorId = post.value("user_id").toString();
                state.hasAttachment = hasAttachment(post);
                state.message = post.value("message").toString();
                state.verifiedActivity = verifiedActivity(object, threadId);
                state.lastViewedAt = object.value(QStringLiteral("last_viewed_at"))
                    .toVariant().toULongLong();
                state.lastReplyAt = object.value(QStringLiteral("last_reply_at"))
                    .toVariant().toULongLong();
                state.unreadReplies = object.value(QStringLiteral("unread_replies")).toInt();
                state.unreadMentions = object.value(QStringLiteral("unread_mentions")).toInt();
            }
            if (callback) {
                callback(state);
            }
        }));
}

void ThreadFollowService::acceptFollowingSnapshot(const QVector<ThreadSummary>& threads)
{
    // Absence from a paginated list does not establish non-membership.
    _snapshotRoots.clear();
    for (const auto& thread : threads) {
        if (thread.id.isEmpty() || _snapshotRoots.contains(thread.id)) continue;
        _snapshotRoots.insert(thread.id);
        _memberships.remove(thread.id);
        resolveMembership(thread.id, true);
    }
}

void ThreadFollowService::resolveMembership(const QString& root, std::optional<bool> state)
{
    const auto callbacks = _lookups.take(root).callbacks;
    if (state.has_value()) {
        if (!*state) _snapshotRoots.remove(root);
        if (!_snapshotRoots.contains(root))
            _memberships.insert(root, new Membership{*state, QDateTime::currentMSecsSinceEpoch() + 60000});
        emit membershipResolved(root, *state);
    }
    for (const auto& callback : callbacks)
        if (callback) callback(state);
}

std::optional<bool> ThreadFollowService::cachedFollowing(const QString& threadId) const
{
    if (_snapshotRoots.contains(threadId))
        return true;
    if (const auto* cached = _memberships.object(threadId);
        cached && cached->expires > QDateTime::currentMSecsSinceEpoch())
        return cached->following;
    return std::nullopt;
}

void ThreadFollowService::queryFollowing(const QString& teamId,
                                         const QString& threadId,
                                         std::function<void(std::optional<bool>)> callback)
{
    if (const auto cached = cachedFollowing(threadId)) {
        if (callback) callback(cached);
        return;
    }
    auto& waiting = _lookups[threadId];
    waiting.callbacks.append(std::move(callback));
    if (!waiting.generation)
        startMembershipLookup(teamId, threadId, false);
}

void ThreadFollowService::refreshFollowing(const QString& teamId,
                                           const QString& threadId)
{
    // An own reply may have changed membership. Keep existing waiters but
    // supersede their GET and let new callers join the fresh lookup.
    _snapshotRoots.remove(threadId);
    _memberships.remove(threadId);
    startMembershipLookup(teamId, threadId, true);
}

void ThreadFollowService::startMembershipLookup(const QString& teamId,
                                                const QString& threadId, bool refresh)
{
    const auto generation = ++_lookupGeneration;
    _lookups[threadId].generation = generation;
    queryThread(teamId, threadId, [this, teamId, threadId, generation, refresh](const ThreadState& state) {
        // Events, accepted snapshots and recovery retire older GETs.
        const auto it = _lookups.constFind(threadId);
        if (it == _lookups.cend() || it->generation != generation) return;
        if (!state.available && !state.notFound) {
            resolveMembership(threadId, std::nullopt);
            return;
        }
        resolveMembership(threadId, state.available);
        if (refresh)
            emit followingChanged(teamId, threadId, state.available);
    });
}

void ThreadFollowService::applyServerFollowingState(const QString& teamId,
                                                    const QString& threadId,
                                                    bool following)
{
    if (threadId.isEmpty())
        return;
    // DM/GM events can omit the team. Membership belongs to the session and root.
    emit subscriptionChanged(threadId, following);
    resolveMembership(threadId, following);
    emit followingChanged(teamId, threadId, following);
}

void ThreadFollowService::queryFollowingThreads(ThreadListCallback callback, Cursor cursor)
{
    // Mattermost keeps the normal Followed list and its Unreads filter as
    // separate snapshots. Some server versions do not populate unread counters
    // on the normal threadsOnly response, so overlay the authoritative unread
    // snapshot instead of trusting those fields. Unread threads outside the
    // first history page are appended so the view can still promote them.
    queryThreads(Listing::Following,
                 [this, callback = std::move(callback)](bool success, QVector<ThreadSummary> followed) mutable {
        if (!success) {
            if (callback) callback(false, {});
            return;
        }
        for (ThreadSummary& thread : followed) {
            thread.unreadReplies = 0;
            thread.unreadMentions = 0;
        }

        queryThreads(Listing::Unread,
                     [callback = std::move(callback), followed = std::move(followed)](
                         bool unreadSuccess, QVector<ThreadSummary> unread) mutable {
            if (!unreadSuccess) {
                if (callback) callback(false, {});
                return;
            }
            QHash<QString, int> followedIndex;
            followedIndex.reserve(followed.size());
            for (int i = 0; i < followed.size(); ++i) {
                if (!followed.at(i).id.isEmpty()) {
                    followedIndex.insert(followed.at(i).id, i);
                }
            }

            int appendedUnread = 0;
            for (ThreadSummary& unreadThread : unread) {
                const auto it = followedIndex.constFind(unreadThread.id);
                if (it == followedIndex.cend()) {
                    followedIndex.insert(unreadThread.id, followed.size());
                    followed.push_back(std::move(unreadThread));
                    ++appendedUnread;
                    continue;
                }
                followed[*it] = std::move(unreadThread);
            }

            qCDebug(lcFollowing).nospace()
                << "merged mode=following history=" << (followed.size() - appendedUnread)
                << " unread=" << unread.size()
                << " appendedUnread=" << appendedUnread
                << " result=" << followed.size();

            if (callback) {
                callback(true, std::move(followed));
            }
        });
    }, cursor);
}

void ThreadFollowService::queryOlderThreads(Cursor cursor, ThreadListCallback callback)
{
    queryThreads(Listing::Following, std::move(callback), cursor);
}

void ThreadFollowService::queryUnreadThreads(ThreadListCallback callback)
{
    queryThreads(Listing::Unread, std::move(callback));
}

void ThreadFollowService::querySubscriptionHistory(ThreadListCallback callback)
{
    queryThreads(Listing::Subscriptions, std::move(callback));
}

void ThreadFollowService::queryThreads(Listing mode, ThreadListCallback callback, Cursor cursor)
{
    const bool unreadOnly = mode == Listing::Unread;
    const auto* user = _backend.getStorage().loginUser;
    if (!user || user->id.isEmpty()) {
        qCDebug(lcFollowing) << "query skipped: login user id is empty";
        if (callback) {
            callback(false, {});
        }
        return;
    }

    auto teamIds = std::make_shared<QStringList>();
    if (cursor && !cursor->teams.isEmpty()) {
        // Keep the first team stable: it alone includes direct threads.
        *teamIds = cursor->teams;
    } else {
        for (const auto& pair : _backend.getStorage().teams) {
            if (!pair.first.isEmpty())
                teamIds->push_back(pair.first);
        }
    }

    qCDebug(lcFollowing).nospace()
        << "query start mode=" << (unreadOnly ? "unread" : "all")
        << " teams=" << teamIds->size()
        << " channels=" << _backend.getStorage().channels.size();

    if (teamIds->isEmpty()) {
        qCDebug(lcFollowing) << "query finished immediately: no teams in Storage";
        if (callback) {
            callback(true, {});
        }
        return;
    }

    auto collected = std::make_shared<QVector<ThreadSummary>>();
    queryTeamPage(teamIds, 0, QString(), mode, collected, std::move(callback), cursor);
}

void ThreadFollowService::queryTeamPage(
    const std::shared_ptr<QStringList>& teamIds,
    int teamIndex,
    const QString& previous,
    Listing mode,
    const std::shared_ptr<QVector<ThreadSummary>>& collected,
    ThreadListCallback callback, Cursor cursor)
{
    const bool unreadOnly = mode == Listing::Unread;
    const bool history = mode == Listing::Subscriptions;
    if (cursor && !cursor->teams.isEmpty()) {
        while (teamIndex < teamIds->size() && !cursor->before.contains(teamIds->at(teamIndex)))
            ++teamIndex;
    }
    if (teamIndex >= teamIds->size()) {
        if (cursor)
            cursor->teams = *teamIds;
        qCDebug(lcFollowing).nospace()
            << "query complete mode=" << (unreadOnly ? "unread" : "all")
            << " collected=" << collected->size();
        if (callback) {
            callback(true, std::move(*collected));
        }
        return;
    }

    const QString teamId = teamIds->at(teamIndex);
    const QString before = cursor ? cursor->before.value(teamId) : previous;
    const bool bounded = cursor && cursor->since;
    const int perPage = (unreadOnly || history || bounded) ? UnreadThreadsPerPage : FollowingThreadsPerPage;

    // Mattermost stores DM/GM threads with an empty ThreadTeamId. A team-scoped
    // query includes them unless excludeDirect=true. Fetch them together with
    // the first team only so CRT replies in direct conversations participate in
    // Following/Attention without repeating the same DM/GM page for every team.
    const bool excludeDirect = teamIndex != 0;
    QString path = QStringLiteral("users/") + _backend.getLoginUser().id
        + QStringLiteral("/teams/") + teamId
        + QStringLiteral("/threads?threadsOnly=true&extended=")
        + ((history || bounded) ? QStringLiteral("false") : QStringLiteral("true"))
        + QStringLiteral("&excludeDirect=")
        + (excludeDirect ? QStringLiteral("true") : QStringLiteral("false"))
        + QStringLiteral("&per_page=")
        + QString::number(perPage);
    if (bounded)
        path += QStringLiteral("&since=") + QString::number(cursor->since);
    if (unreadOnly) {
        path += QStringLiteral("&unread=true");
    }
    if (!before.isEmpty()) {
        path += QStringLiteral("&before=") + QString::fromLatin1(QUrl::toPercentEncoding(before));
    }

    const bool continuationPage = !before.isEmpty();
    qCDebug(lcFollowing).nospace()
        << "request mode=" << (unreadOnly ? "unread" : "all")
        << " team=" << (teamIndex + 1) << '/' << teamIds->size()
        << " page=" << (continuationPage ? "next" : "first")
        << " excludeDirect=" << excludeDirect
        << " perPage=" << perPage;

    NetworkRequest request(_backend.networkSession(), path);
    if (history || (cursor && continuationPage))
        request.setPriority(QNetworkRequest::LowPriority);
    _httpConnector.get(request, HttpResponseCallback(
        [this, mode, cursor, history, teamIds, teamIndex, teamId, before, continuationPage, unreadOnly, perPage, collected,
         callback = std::move(callback)](const QJsonDocument& doc,
                                          const QNetworkReply& reply) mutable {
            const int httpStatus = reply.attribute(
                QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QJsonObject root = doc.object();
            const auto threadList = root.value(QStringLiteral("threads"));
            // A transport error or malformed response is not an authoritative
            // empty list. Discard the whole multi-team/multi-page snapshot.
            if (reply.error() != QNetworkReply::NoError || !doc.isObject()
                || (!threadList.isArray() && !threadList.isNull())) {
                qCWarning(lcFollowing) << "Thread snapshot failed" << teamId
                    << "unread" << unreadOnly << "HTTP" << httpStatus << reply.error();
                if (callback) callback(false, {});
                return;
            }
            const QJsonArray threads = threadList.toArray();

            qCDebug(lcFollowing).nospace()
                << "response mode=" << (unreadOnly ? "unread" : "all")
                << " team=" << (teamIndex + 1) << '/' << teamIds->size()
                << " page=" << (continuationPage ? "next" : "first")
                << " networkError=" << static_cast<int>(reply.error())
                << " http=" << httpStatus
                << " jsonObject=" << doc.isObject()
                << " pageThreads=" << threads.size()
                << " total=" << root.value(QStringLiteral("total")).toVariant().toLongLong()
                << " totalUnreadThreads="
                << root.value(QStringLiteral("total_unread_threads")).toVariant().toLongLong()
                << " totalUnreadMentions="
                << root.value(QStringLiteral("total_unread_mentions")).toVariant().toLongLong();

            int missingPost = 0;
            int missingChannelId = 0;
            int pageUnreadEntries = 0;
            QString lastThreadId;
            for (const QJsonValue& value : threads) {
                const QJsonObject object = value.toObject();
                if (!object.value(QStringLiteral("post")).isObject()) {
                    ++missingPost;
                }
                const QJsonObject post = object.value(QStringLiteral("post")).toObject();

                ThreadSummary entry;
                entry.id = object.value(QStringLiteral("id")).toString();
                entry.channelId = post.value(QStringLiteral("channel_id")).toString();
                entry.teamId = teamId;
                if (history) {
                    static const QRegularExpression validId(QStringLiteral("^[a-z0-9]{26}$"));
                    if (!validId.match(entry.id).hasMatch()) {
                        if (callback) callback(false, {});
                        return;
                    }
                    lastThreadId = entry.id;
                    entry.lastReplyAt = verifiedActivity(object, entry.id);
                    if (post.value("user_id").toString() == _backend.getLoginUser().id)
                        entry.ownRootAt = post.value("create_at").toVariant().toULongLong();
                    if (entry.lastReplyAt && !entry.channelId.isEmpty())
                        collected->push_back(std::move(entry));
                    continue;
                }
                entry.authorId = post.value(QStringLiteral("user_id")).toString();
                entry.hasAttachment = hasAttachment(post);
                entry.message = post.value(QStringLiteral("message")).toString();
                entry.lastViewedAt = object.value(QStringLiteral("last_viewed_at"))
                    .toVariant().toULongLong();
                entry.lastReplyAt = object.value(QStringLiteral("last_reply_at"))
                    .toVariant().toULongLong();
                if (entry.lastReplyAt == 0) {
                    entry.lastReplyAt = post.value(QStringLiteral("create_at"))
                        .toVariant().toULongLong();
                }
                entry.unreadReplies = object.value(QStringLiteral("unread_replies")).toInt();
                entry.unreadMentions = object.value(QStringLiteral("unread_mentions")).toInt();
                entry.urgent = object.value(QStringLiteral("is_urgent")).toBool();

                if (cursor && entry.lastReplyAt)
                    cursor->oldest.insert(teamId, entry.lastReplyAt);
                if (entry.channelId.isEmpty()) {
                    ++missingChannelId;
                }
                if (entry.unreadReplies > 0 || entry.unreadMentions > 0) {
                    ++pageUnreadEntries;
                }
                if (!entry.id.isEmpty()) {
                    lastThreadId = entry.id;
                    collected->push_back(std::move(entry));
                }
            }

            qCDebug(lcFollowing).nospace()
                << "parsed mode=" << (unreadOnly ? "unread" : "all")
                << " team=" << (teamIndex + 1) << '/' << teamIds->size()
                << " pageEntries=" << threads.size()
                << " unreadEntries=" << pageUnreadEntries
                << " missingPost=" << missingPost
                << " missingChannelId=" << missingChannelId
                << " collected=" << collected->size();

            // Following mirrors Mattermost's normal list and therefore loads
            // one page per team initially. Older followed history will be
            // requested by the view on demand instead of being exhausted here.
            if (mode == Listing::Following) {
                if (cursor) {
                    if (cursor->since && threads.size() == perPage
                        && (lastThreadId.isEmpty() || lastThreadId == before)) {
                        if (callback) callback(false, {});
                        return;
                    }
                    if (threads.size() == perPage && !lastThreadId.isEmpty() && lastThreadId != before)
                        cursor->before.insert(teamId, lastThreadId);
                    else
                        cursor->before.remove(teamId);
                }
                queryTeamPage(teamIds, teamIndex + 1, QString(), mode, collected,
                              std::move(callback), cursor);
                return;
            }

            if (threads.size() == perPage) {
                // An invalid or non-advancing cursor cannot be treated as
                // completion, nor can it trigger an unbounded request loop.
                if (lastThreadId.isEmpty() || lastThreadId == before) {
                    qCWarning(lcFollowing) << "Thread snapshot pagination did not advance" << teamId;
                    if (callback) callback(false, {});
                    return;
                }
                queryTeamPage(teamIds, teamIndex, lastThreadId, mode, collected,
                              std::move(callback));
                return;
            }
            queryTeamPage(teamIds, teamIndex + 1, QString(), mode, collected,
                          std::move(callback));
        }));
}

void ThreadFollowService::queryLastOwnReply(const ThreadSummary& thread, uint64_t since,
                                            OwnReplyCallback callback, const QString& before,
                                            uint64_t beforeTime)
{
    // Read only the recent suffix. Do not ingest it into a chat, acknowledge
    // reads, or fetch attachments for background subscription maintenance.
    const auto path = PostRepository::threadRequestPath(thread.id, 100, before, beforeTime, QStringLiteral("up"));
    NetworkRequest request(_backend.networkSession(), path);
    request.setPriority(QNetworkRequest::LowPriority);
    _httpConnector.get(request, HttpResponseCallback(
        [this, thread, since, before, beforeTime, callback = std::move(callback)](
            const QJsonDocument& doc, const QNetworkReply& reply) mutable {
            const auto object = doc.object();
            const auto posts = object.value("posts").toObject();
            const auto root = posts.value(thread.id).toObject();
            if (reply.error() != QNetworkReply::NoError || !object.value("posts").isObject()
                || (before.isEmpty() && root.value("channel_id").toString() != thread.channelId)) {
                callback(std::nullopt);
                return;
            }
            QString oldest;
            uint64_t oldestAt = 0, latest = 0;
            uint64_t newest = root.value("create_at").toVariant().toULongLong();
            for (auto it = posts.begin(); it != posts.end(); ++it) {
                if (it.key() == thread.id || it.key() == before)
                    continue;
                const auto post = it.value().toObject();
                const auto created = post.value("create_at").toVariant().toULongLong();
                const auto author = post.value("user_id").toString();
                if (!created || author.isEmpty() || post.value("root_id").toString() != thread.id
                    || post.value("channel_id").toString() != thread.channelId
                    || (beforeTime && (created > beforeTime || (created == beforeTime && it.key() >= before)))) {
                    callback(std::nullopt);
                    return;
                }
                if (created > newest)
                    newest = created;
                if (author == _backend.getLoginUser().id && created >= since && created > latest)
                    latest = created;
                if (!oldestAt || created < oldestAt || (created == oldestAt && it.key() < oldest)) {
                    oldest = it.key();
                    oldestAt = created;
                }
            }
            // A lagging history replica can hide a more recent own reply.
            if ((before.isEmpty() && newest != thread.lastReplyAt)
                || (!oldestAt && object.value("has_next").toBool())) {
                callback(std::nullopt);
                return;
            }
            if (latest || oldestAt < since || !object.value("has_next").toBool(!oldest.isEmpty())) {
                callback(latest);
                return;
            }
            queryLastOwnReply(thread, since, std::move(callback), oldest, oldestAt);
        }));
}

void ThreadFollowService::setFollowing(const QString& teamId,
                                       const QString& threadId,
                                       bool following,
                                       std::function<void(bool)> callback)
{
    changeFollowing(teamId, threadId, following, std::move(callback));
}

void ThreadFollowService::toggleFollowing(const QString& teamId,
                                         const QString& threadId,
                                         std::function<void(bool)> callback)
{
    changeFollowing(teamId, threadId, std::nullopt, std::move(callback));
}

void ThreadFollowService::changeFollowing(const QString& teamId, const QString& threadId,
                                           std::optional<bool> desired, std::function<void(bool)> callback)
{
    if (teamId.isEmpty() || threadId.isEmpty() || _backend.getLoginUser().id.isEmpty()
        || _backend.networkSession().retired() || followUpdatePending(threadId)) {
        if (callback)
            callback(false);
        return;
    }

    // Reserve the mutation before resolving membership. A second control
    // must not start another toggle while the first click awaits a GET.
    _pendingUpdates.insert(threadId);
    emit followUpdateChanged(threadId);
    auto finish = [this, threadId, callback = std::move(callback)](bool success) {
        _pendingUpdates.remove(threadId);
        emit followUpdateChanged(threadId);
        if (callback)
            callback(success);
    };
    auto send = [this, teamId, threadId, finish](std::optional<bool> following) {
        if (!following || _backend.networkSession().retired()) {
            finish(false);
            return;
        }
        NetworkRequest request(_backend.networkSession(), threadPath(teamId, threadId) + QStringLiteral("/following"));
        const auto completed = HttpResponseCallback(
            [this, teamId, threadId, following = *following, finish](
                const QJsonDocument&, const QNetworkReply& reply) {
                const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const bool success = reply.error() == QNetworkReply::NoError
                    && status >= 200 && status < 300;
                if (success)
                    applyServerFollowingState(teamId, threadId, following);
                finish(success);
            });
        if (*following)
            _httpConnector.put(request, QByteArrayCreator(QJsonObject{}), completed);
        else
            _httpConnector.del(request, QByteArrayCreator(QByteArray()), completed);
    };
    if (desired.has_value()) {
        send(desired);
    } else {
        queryFollowing(teamId, threadId, [send](std::optional<bool> current) {
            send(current.has_value() ? std::optional<bool>(!*current) : std::nullopt);
        });
    }
}

void ThreadFollowService::markThreadUnread(const QString& teamId,
                                           const QString& threadId,
                                           const QString& postId,
                                           std::function<void(bool)> callback)
{
    const QString userId = _backend.getLoginUser().id;
    if (userId.isEmpty() || teamId.isEmpty() || threadId.isEmpty() || postId.isEmpty()) {
        if (callback) {
            callback(false);
        }
        return;
    }

    NetworkRequest request(_backend.networkSession(), threadUnreadPath(userId, teamId, threadId, postId));
    _httpConnector.post(
        request, QByteArrayCreator(QByteArray {}),
        HttpResponseCallback([callback = std::move(callback)](
                                 QVariant status, const QJsonDocument&) mutable {
            if (callback) {
                callback(status.toInt() == QNetworkReply::NoError);
            }
        }));
}

void ThreadFollowService::markThreadRead(const QString& teamId,
                                         const QString& threadId,
                                         std::function<void(bool)> callback)
{
    if (teamId.isEmpty() || threadId.isEmpty() || _backend.getLoginUser().id.isEmpty()) {
        if (callback) {
            callback(false);
        }
        return;
    }

    markThreadReadThrough(teamId, threadId,
        static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch()),
        std::move(callback));
}

void ThreadFollowService::markThreadReadThrough(
    const QString& teamId, const QString& threadId, uint64_t lastReadAt,
    std::function<void(bool)> callback)
{
    if (teamId.isEmpty() || threadId.isEmpty() || !lastReadAt
        || _backend.getLoginUser().id.isEmpty()) {
        if (callback) {
            callback(false);
        }
        return;
    }
    NetworkRequest request(_backend.networkSession(), threadPath(teamId, threadId)
                           + QStringLiteral("/read/") + QString::number(lastReadAt));
    _httpConnector.put(request, QByteArrayCreator(QJsonObject {}),
                       HttpResponseCallback([this, teamId, threadId, callback = std::move(callback)](
                                                QVariant status, const QJsonDocument&) mutable {
        const bool success = status.toInt() == QNetworkReply::NoError;
        if (success) {
            // Both Attention and Following treat followingChanged(true) as a
            // followed-thread state invalidation and reconcile their independent
            // server snapshots. A successful read changes that state even though
            // membership itself remains true.
            emit followingChanged(teamId, threadId, true);
        }
        if (callback) {
            callback(success);
        }
    }));
}

} // namespace Mattermost
