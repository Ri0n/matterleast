/**
 * @file ThreadFollowService.h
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

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include <QObject>
#include <QCache>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "HTTPConnector.h"

namespace Mattermost {

class Backend;

class ThreadFollowService : public QObject
{
    Q_OBJECT
public:
    // Per-user ThreadResponse state. lastViewedAt is the canonical Mattermost
    // read boundary used by thread navigation.
    struct ThreadState {
        QString channelId, authorId, message;
        bool hasAttachment = false;
        bool available = false;
        bool notFound = false;
        uint64_t verifiedActivity = 0;
        uint64_t lastViewedAt = 0;
        uint64_t lastReplyAt = 0;
        int unreadReplies = 0;
        int unreadMentions = 0;
    };

    /** Compact followed-thread row returned by Mattermost's CRT API. */
    struct ThreadSummary {
        QString id;
        QString channelId;
        QString teamId;
        QString authorId;
        QString message;
        uint64_t lastViewedAt = 0;
        uint64_t lastReplyAt = 0;
        int unreadReplies = 0;
        int unreadMentions = 0;
        bool urgent = false;
        bool synthetic = false;
        uint64_t ownRootAt = 0;
        bool hasAttachment = false;
    };

    static bool hasAttachment(const QJsonObject& post);
    using ThreadStateCallback = std::function<void(const ThreadState&)>;
    using ThreadListCallback = std::function<void(bool success, QVector<ThreadSummary>)>;

    static ThreadFollowService& instance(Backend& backend);

    void queryThread(const QString& teamId, const QString& threadId,
                     ThreadStateCallback callback);
    // A floating toolbar must not initiate a membership request on hover.
    std::optional<bool> cachedFollowing(const QString& threadId) const;
    void queryFollowing(const QString& teamId, const QString& threadId,
                        std::function<void(std::optional<bool>)> callback);
    /** Re-query server follow membership and publish the authoritative state. */
    void refreshFollowing(const QString& teamId, const QString& threadId);
    /** Apply a server-originated follow state to local listeners. */
    void applyServerFollowingState(const QString& teamId,
                                   const QString& threadId,
                                   bool following);
    void acceptFollowingSnapshot(const QVector<ThreadSummary>& threads);
    // Activity consumes one normal page at a time, including cached results.
    static constexpr int FollowingThreadsPerPage = 25;
    struct FollowingCursor {
        QStringList teams;
        QHash<QString, QString> before;
        QHash<QString, quint64> oldest;
        quint64 since = 0;
        QSet<QString> ignored; // Deleted or unfollowed while this page was in flight.
    };
    using Cursor = std::shared_ptr<FollowingCursor>;
    void queryFollowingThreads(ThreadListCallback callback, Cursor cursor = {});
    void queryOlderThreads(Cursor cursor, ThreadListCallback callback);
    void queryUnreadThreads(ThreadListCallback callback);
    void querySubscriptionHistory(ThreadListCallback callback);
    // nullopt means the history could not be verified. Zero means no own reply in range.
    using OwnReplyCallback = std::function<void(std::optional<uint64_t>)>;
    void queryLastOwnReply(const ThreadSummary& thread, uint64_t since, OwnReplyCallback callback,
                           const QString& before = {}, uint64_t beforeTime = 0);
    void setFollowing(const QString& teamId, const QString& threadId, bool following,
                      std::function<void(bool)> callback = {});
    // Invert the confirmed state, resolving unknown membership on demand.
    void toggleFollowing(const QString& teamId, const QString& threadId,
                         std::function<void(bool)> callback = {});
    bool followUpdatePending(const QString& threadId) const { return _pendingUpdates.contains(threadId); }
    void markThreadUnread(const QString& teamId, const QString& threadId,
                          const QString& postId,
                          std::function<void(bool)> callback = {});
    void markThreadRead(const QString& teamId, const QString& threadId,
                        std::function<void(bool)> callback = {});
    /** Persist a concrete partial read boundary, without consuming later replies. */
    void markThreadReadThrough(const QString& teamId, const QString& threadId,
                               uint64_t lastReadAt,
                               std::function<void(bool)> callback = {});

signals:
    /**
     * A followed thread's server-owned state changed. `following` is the current
     * membership state and may therefore be emitted as true again when read
     * metadata changes without changing follow membership.
     */
    void followingChanged(const QString& teamId, const QString& threadId, bool following);
    // Membership decisions for open controls, without invalidating the list or restarting auto-unfollow.
    void membershipResolved(const QString& threadId, bool following);
    // Actual follow commands/events only, never a membership lookup or read receipt.
    void subscriptionChanged(const QString& threadId, bool following);
    void followUpdateChanged(const QString& threadId);

private:
    explicit ThreadFollowService(Backend& backend);
    void changeFollowing(const QString& teamId, const QString& threadId,
                         std::optional<bool> desired, std::function<void(bool)> callback);
    QString threadPath(const QString& teamId, const QString& threadId) const;
    enum class Listing { Following, Unread, Subscriptions };
    void queryThreads(Listing mode, ThreadListCallback callback, Cursor cursor = {});
    void queryTeamPage(const std::shared_ptr<QStringList>& teamIds,
                       int teamIndex,
                       const QString& before,
                       Listing mode,
                       const std::shared_ptr<QVector<ThreadSummary>>& collected,
                       ThreadListCallback callback, Cursor cursor = {});

    Backend& _backend;
    HTTPConnector _httpConnector;
    QSet<QString> _pendingUpdates;
    using MembershipCallback = std::function<void(std::optional<bool>)>;
    struct Membership { bool following; qint64 expires; };
    QCache<QString, Membership> _memberships{512};
    QSet<QString> _snapshotRoots;
    struct Lookup {
        quint64 generation = 0;
        QVector<MembershipCallback> callbacks;
    };
    quint64 _lookupGeneration = 0;
    QHash<QString, Lookup> _lookups;
    void startMembershipLookup(const QString& teamId, const QString& threadId, bool refresh);
    void resolveMembership(const QString& root, std::optional<bool> state);
};

} // namespace Mattermost
