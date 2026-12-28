/**
 * @file UserProfileService.h
 * @brief Lazy, batched Mattermost user profile loading.
 */

#pragma once

#include <cstdint>
#include <functional>

#include <QMap>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <QVariantList>

#include "backend/HTTPConnector.h"
#include "backend/RequestCooldown.h"

class QJsonArray;
class QJsonObject;

namespace Mattermost {

class Backend;
class BackendChannel;
class BackendTeam;
class BackendUser;

struct UserSearchOptions {
    QString term;
    QString teamId;
    QString notInTeamId;
    QString inChannelId;
    QString notInChannelId;
    int limit = 100;
    bool allowInactive = false;
};

struct ChannelMembershipSearchResult {
    QVector<const BackendUser*> users;
    QSet<QString> memberIds;
};

struct UserAutocompleteProfile {
    QString id;
    QString username;
    QString firstName;
    QString lastName;
    QString nickname;

    QString displayName() const
    {
        if (!firstName.isEmpty()) {
            return lastName.isEmpty()
                ? firstName : firstName + QLatin1Char(' ') + lastName;
        }
        return username;
    }
};

struct UserAutocompleteResult {
    bool success = false;
    QVector<UserAutocompleteProfile> inChannel;
    QVector<UserAutocompleteProfile> outOfChannel;
};

class UserProfileService : public QObject {
    Q_OBJECT
public:
    static UserProfileService& instance(Backend& backend);

    void clear();

    void ensureUser(const QString& userId,
                    std::function<void(const BackendUser*)> callback = {}, bool retryNow = false);
    /** Resolve an exact Mattermost username, using cache first and then the server. */
    void ensureUserByUsername(const QString& username,
                              std::function<void(const BackendUser*)> callback = {});
    // Reuse in-flight requests and cooldowns without scanning the profile cache.
    void requestUserByUsername(const QString& username,
                               std::function<void(const BackendUser*)> callback);
    // Optional, authenticated profile attributes; loaded only for an opened profile.
    void retrieveProfileAttributes(const QString& userId, std::function<void(QVariantList)> callback);
    static QVariantList profileAttributes(const QJsonArray& fields, const QJsonObject& values);
    void ensureUsers(const QStringList& userIds,
                     std::function<void()> callback = {});
    void ensureStatuses(const QStringList& userIds,
                        std::function<void()> callback = {});
    static bool matchesUserSearch(const BackendUser& user, const QString& term);
    void resolveDirectoryLogins(const QStringList& logins, std::function<void(QStringList)> done);
    void searchUsers(const UserSearchOptions& options,
                     std::function<void(QVector<const BackendUser*>)> callback);
    // Two bounded searches classify both selectable users and existing members
    // without depending on the materialized channel-members cache.
    void searchChannelMembershipCandidates(UserSearchOptions options,
        std::function<void(ChannelMembershipSearchResult)> callback);
    void autocompleteUsers(const QString& name,
                           const QString& teamId,
                           const QString& channelId,
                           int limit,
                           std::function<void(UserAutocompleteResult)> callback);

    /** Query the authoritative channel member count without loading member rows. */
    void queryChannelMemberCount(BackendChannel& channel,
                                 std::function<void(int)> callback);

    /**
     * Load one server page of channel users in username order, resolve the
     * corresponding membership roles/statuses in batches, and return user IDs
     * in the same page order. This is the paged primitive for virtual member lists.
     */
    void loadChannelMembersPage(BackendChannel& channel,
                                int page,
                                int perPage,
                                std::function<void(QStringList)> callback);

    /** Fetch missing membership records (or refresh the entire supplied page) in one request. */
    void loadChannelMemberRolesByIds(BackendChannel& channel,
                                     const QStringList& userIds,
                                     std::function<void()> callback,
                                     bool refresh = false);

    void ensureTeamMembers(BackendTeam& team,
                           std::function<void()> callback = {});
    /** Load a group DM's small member set and rebuild its client-side title. */
    void ensureGroupChannelMembers(BackendChannel& channel,
                                   std::function<void()> callback = {});
    // Idempotent title hydration for admitted sidebar conversations. Other
    // consumers can still request a fresh membership page explicitly.
    void ensureSidebarGroupDisplayName(BackendChannel& channel);

signals:
    // A profile may arrive after the first lookup of an already-visible post.
    void profileResolved(const QString& userId);

private:
    explicit UserProfileService(Backend& backend);

    void invalidatePendingWork();
    void scheduleFlush();
    void flushProfiles();
    void flushStatuses();
    void requestProfileBatch(const QStringList& userIds, int attempt);
    void finishProfile(const QString& userId, const BackendUser* user);
    void resolveReferences(BackendUser& user);
    void finishMemberProfiles(const QStringList& userIds,
                              std::function<void()> callback);
    void refreshPresence();
    void refreshKnownUsersSince(qint64 since);

    Backend& backend;
    HTTPConnector httpConnector;

    QSet<QString> queuedUserIds;
    QSet<QString> inFlightUserIds;
    QSet<const BackendChannel*> sidebarGroupTitles;
    quint64 _profileGeneration = 0;
    QMap<QString, QVector<std::function<void(const BackendUser*)>>> waiters;
    QMap<QString, QVector<std::function<void(const BackendUser*)>>> usernameWaiters;
    // Bounded failure cooldown; never store a duplicate positive profile.
    RequestCooldown usernameFailures;
    RequestCooldown profileFailures;
    RequestCooldown statusFailures;
    QMap<QString, quint64> queuedStatuses;
    QMap<QString, QVector<std::function<void()>>> statusWaiters;
    bool statusBusy = false;
    qint64 disconnectedAt = 0;
    bool flushScheduled = false;
};

} // namespace Mattermost
