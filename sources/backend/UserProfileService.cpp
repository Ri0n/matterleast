/**
 * @file UserProfileService.cpp
 * @brief Lazy, batched Mattermost user profile loading.
 */

#include "UserProfileService.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include "backend/Backend.h"
#include "graphics/AvatarImage.h"
#include "backend/NetworkRequest.h"
#include "backend/QByteArrayCreator.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendTeamMember.h"
#include "backend/types/BackendUser.h"

namespace Mattermost {

namespace {

constexpr int MaxProfilesPerRequest = 100;
constexpr int MaxStatusesPerRequest = 200;
constexpr int MembersPerPage = 200;
constexpr int MissingProfilesWaitMs = 100;
constexpr qint64 ProfileReconnectClockSkewAllowanceMs = 5 * 60 * 1000;

QStringList uniqueNonEmptyIds(const QStringList& userIds)
{
    QSet<QString> unique;
    for (const QString& userId : userIds) {
        if (!userId.isEmpty()) {
            unique.insert(userId);
        }
    }
    return unique.values();
}

} // namespace

UserProfileService& UserProfileService::instance(Backend& backend)
{
    // Services are QObject children of Backend. A raw pointer kept here outlives
    // the Backend key and becomes dangling after Backend destruction; a later
    // Backend can reuse the same address and accidentally receive the dead
    // service. QPointer is cleared by QObject destruction, so address reuse
    // correctly creates a fresh backend-scoped service.
    static QMap<Backend*, QPointer<UserProfileService>> instances;
    QPointer<UserProfileService>& service = instances[&backend];
    if (!service) {
        service = new UserProfileService(backend);
    }
    return *service;
}

UserProfileService::UserProfileService(Backend& backend)
    : QObject(&backend)
    , backend(backend)
    , httpConnector(&backend.networkSession())
{
    connect(&httpConnector, &HTTPConnector::onNetworkError,
            &backend, &Backend::onNetworkError);
    connect(&httpConnector, &HTTPConnector::onHttpError,
            &backend, &Backend::onHttpError);

    connect(&backend, &Backend::sessionEnding,
            this, &UserProfileService::invalidatePendingWork);

    connect(&backend, &Backend::onWebSocketDisconnect, this, [this] {
        if (disconnectedAt == 0) {
            disconnectedAt = QDateTime::currentMSecsSinceEpoch();
        }
    });
    connect(&backend, &Backend::onWebSocketConnect, this, [this] {
        if (disconnectedAt == 0) {
            return;
        }

        const qint64 since = disconnectedAt;
        disconnectedAt = 0;
        refreshKnownUsersSince(since);
    });
}

void UserProfileService::invalidatePendingWork()
{
    ++_profileGeneration;
    queuedUserIds.clear();
    inFlightUserIds.clear();
    inFlightAvatarKeys.clear();
    waiters.clear();
    disconnectedAt = 0;
    flushScheduled = false;
}

void UserProfileService::clear()
{
    invalidatePendingWork();
    httpConnector.reset();

    // The legacy startup path happened to load the login user's avatar at the
    // end of retrieveAllUsers(). With the global directory preload gone, make
    // the two pieces of login-user state explicit and defer them one event-loop
    // turn so MainWindow has installed its avatar/status signal handlers first.
    const auto generation = _profileGeneration;
    QTimer::singleShot(0, this, [this, generation] {
        const auto* user = backend.getStorage().loginUser;
        if (generation != _profileGeneration || !user || user->id.isEmpty()) {
            return;
        }
        const QString loginUserId = user->id;

        ensureStatuses(QStringList {loginUserId});
        if (const BackendUser* loginUser = backend.getStorage().getUserById(loginUserId)) {
            ensureAvatar(*loginUser);
        }
    });
}

void UserProfileService::ensureUser(const QString& userId,
                                    std::function<void(const BackendUser*)> callback)
{
    if (userId.isEmpty()) {
        if (callback) {
            callback(nullptr);
        }
        return;
    }

    if (BackendUser* user = backend.getStorage().getUserById(userId)) {
        if (callback) {
            callback(user);
        }
        return;
    }

    if (callback) {
        waiters[userId].push_back(std::move(callback));
    }

    if (!queuedUserIds.contains(userId) && !inFlightUserIds.contains(userId)) {
        queuedUserIds.insert(userId);
        scheduleFlush();
    }
}

void UserProfileService::ensureUserByUsername(
    const QString& username,
    std::function<void(const BackendUser*)> callback)
{
    if (username.isEmpty()) {
        if (callback) {
            callback(nullptr);
        }
        return;
    }

    for (const auto& entry : backend.getStorage().getAllUsers()) {
        const BackendUser& user = entry.second;
        if (user.username.compare(username, Qt::CaseInsensitive) == 0) {
            if (callback) {
                callback(&user);
            }
            return;
        }
    }

    const QString encodedUsername =
        QString::fromLatin1(QUrl::toPercentEncoding(username));
    NetworkRequest request(backend.networkSession(), 
        QStringLiteral("users/username/") + encodedUsername);
    httpConnector.get(request, HttpResponseCallback(
        [this, username, callback = std::move(callback)](
            const QJsonDocument& doc) mutable {
            const QJsonObject object = doc.object();
            const QString resolvedUsername =
                object.value(QStringLiteral("username")).toString();
            if (resolvedUsername.isEmpty()
                || resolvedUsername.compare(
                       username, Qt::CaseInsensitive) != 0) {
                if (callback) {
                    callback(nullptr);
                }
                return;
            }

            BackendUser* user = backend.getStorage().addUser(object);
            if (user) {
                resolveReferences(*user);
            }
            if (callback) {
                callback(user);
            }
        }));
}

void UserProfileService::ensureUsers(const QStringList& userIds,
                                     std::function<void()> callback)
{
    const QStringList ids = uniqueNonEmptyIds(userIds);
    if (ids.isEmpty()) {
        if (callback) {
            callback();
        }
        return;
    }

    const auto remaining = std::make_shared<int>(static_cast<int>(ids.size()));
    const auto completed = std::make_shared<bool>(false);

    for (const QString& userId : ids) {
        ensureUser(userId, [remaining, completed, callback](const BackendUser*) {
            --*remaining;
            if (*remaining == 0 && !*completed) {
                *completed = true;
                if (callback) {
                    callback();
                }
            }
        });
    }
}

void UserProfileService::ensureAvatar(const BackendUser& user)
{
    if (user.id.isEmpty()) {
        return;
    }

    BackendUser* storedUser = backend.getStorage().getUserById(user.id);
    if (!storedUser) {
        return;
    }

    const uint64_t pictureVersion = storedUser->last_picture_update;
    if (!storedUser->avatar.isNull()
        && storedUser->avatar_picture_update == pictureVersion) {
        return;
    }

    const QString key = storedUser->id + QLatin1Char(':')
        + QString::number(static_cast<qulonglong>(pictureVersion));
    if (inFlightAvatarKeys.contains(key)) {
        return;
    }
    inFlightAvatarKeys.insert(key);
    requestAvatar(storedUser->id, pictureVersion, 0);
}

void UserProfileService::requestAvatar(const QString& userId,
                                      uint64_t pictureVersion, int attempt)
{
    const QString pictureVersionString = QString::number(
        static_cast<qulonglong>(pictureVersion));
    const QString key = userId + QLatin1Char(':') + pictureVersionString;
    const quint64 generation = _profileGeneration;

    NetworkRequest request(backend.networkSession(), 
        QStringLiteral("users/") + userId + QStringLiteral("/image?_=")
            + pictureVersionString,
        true);
    request.setPriority(QNetworkRequest::LowPriority);
    request.setAttribute(QNetworkRequest::BackgroundRequestAttribute, true);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::PreferCache);

    httpConnector.get(request, HttpResponseCallback(
        [this, key, userId, pictureVersion, attempt, generation](
            QVariant status, QByteArray data) {
            if (generation != _profileGeneration) {
                return;
            }
            BackendUser* currentUser = backend.getStorage().getUserById(userId);
            if (!currentUser || currentUser->last_picture_update != pictureVersion) {
                inFlightAvatarKeys.remove(key);
                return;
            }

            AvatarData avatar(std::move(data));
            // Temporary graphical validation bridge: keep the existing
            // invalid-image retry contract and prime the shared GUI cache.
            if (status.toInt() != QNetworkReply::NoError
                || avatarPixmap(avatar).isNull()) {
                // One transient image request used to leave a blank avatar
                // indefinitely. Keep a single in-flight key across bounded
                // backoff so multiple visible posts cannot start retry storms.
                if (attempt < 2) {
                    QTimer::singleShot(1000 * (attempt + 1), this,
                        [this, key, userId, pictureVersion, attempt, generation] {
                            if (generation == _profileGeneration
                                && inFlightAvatarKeys.contains(key)) {
                                requestAvatar(userId, pictureVersion, attempt + 1);
                            }
                        });
                } else {
                    inFlightAvatarKeys.remove(key);
                }
                return;
            }

            inFlightAvatarKeys.remove(key);
            currentUser->avatar = std::move(avatar);
            currentUser->avatar_picture_update = pictureVersion;
            emit currentUser->onAvatarChanged();
        }));
}

void UserProfileService::ensureStatuses(const QStringList& userIds,
                                        std::function<void()> callback)
{
    QStringList ids;
    for (const QString& userId : uniqueNonEmptyIds(userIds)) {
        if (backend.getStorage().getUserById(userId)) {
            ids.push_back(userId);
        }
    }

    if (ids.isEmpty()) {
        if (callback) {
            callback();
        }
        return;
    }

    const auto pending = std::make_shared<QStringList>(std::move(ids));
    const auto fetchNext = std::make_shared<std::function<void()>>();
    const auto generation = _profileGeneration;

    *fetchNext = [this, callback, pending, generation, next = std::weak_ptr(fetchNext)] {
        if (generation != _profileGeneration) {
            return;
        }
        if (pending->isEmpty()) {
            if (callback) {
                callback();
            }
            return;
        }

        QJsonArray payload;
        QHash<QString, quint64> revisions;
        const int batchSize = std::min(
            MaxStatusesPerRequest, static_cast<int>(pending->size()));
        revisions.reserve(batchSize);
        for (int i = 0; i < batchSize; ++i) {
            const QString userId = pending->takeFirst();
            if (auto* user = backend.getStorage().getUserById(userId)) {
                revisions.insert(userId, ++user->statusRevision);
                payload.push_back(userId);
            }
        }

        NetworkRequest request(backend.networkSession(), QStringLiteral("users/status/ids"));
        httpConnector.post(request, QByteArrayCreator(payload),
                           HttpResponseCallback([this, generation, next = next.lock(),
                                                 revisions = std::move(revisions)](const QJsonDocument& doc) {
            if (generation != _profileGeneration) {
                return;
            }
            for (const auto& value : doc.array()) {
                const QJsonObject object = value.toObject();
                const QString userId = object.value(QStringLiteral("user_id")).toString();
                const auto revision = revisions.constFind(userId);
                auto* user = backend.getStorage().getUserById(userId);
                if (!user || revision == revisions.cend() || user->statusRevision != *revision) {
                    continue;
                }

                const QString status = object.value(QStringLiteral("status")).toString();
                const uint64_t lastActivity = object.value(QStringLiteral("last_activity_at"))
                    .toVariant().toULongLong();
                const bool statusChanged = user->status != status;
                user->status = status;
                user->lastActivity = lastActivity;
                if (statusChanged) {
                    emit user->onStatusChanged();
                }
            }
            (*next)();
        }));
    };

    (*fetchNext)();
}

void UserProfileService::searchUsers(
    const UserSearchOptions& options,
    std::function<void(QVector<const BackendUser*>)> callback)
{
    QJsonObject payload {
        {QStringLiteral("term"), options.term},
        {QStringLiteral("allow_inactive"), options.allowInactive},
        {QStringLiteral("limit"), std::max(1, options.limit)},
    };

    if (!options.teamId.isEmpty()) {
        payload.insert(QStringLiteral("team_id"), options.teamId);
    }
    if (!options.notInTeamId.isEmpty()) {
        payload.insert(QStringLiteral("not_in_team_id"), options.notInTeamId);
    }
    if (!options.inChannelId.isEmpty()) {
        payload.insert(QStringLiteral("in_channel_id"), options.inChannelId);
    }
    if (!options.notInChannelId.isEmpty()) {
        payload.insert(QStringLiteral("not_in_channel_id"), options.notInChannelId);
    }

    NetworkRequest request(backend.networkSession(), QStringLiteral("users/search"));
    httpConnector.post(request, QByteArrayCreator(payload),
                       HttpResponseCallback([this, callback](const QJsonDocument& doc) {
        QVector<const BackendUser*> users;
        users.reserve(doc.array().size());

        for (const auto& value : doc.array()) {
            BackendUser* user = backend.getStorage().addUser(value.toObject());
            if (!user) {
                continue;
            }
            resolveReferences(*user);
            users.push_back(user);
        }

        if (callback) {
            callback(std::move(users));
        }
    }));
}

void UserProfileService::autocompleteUsers(
    const QString& name,
    const QString& teamId,
    const QString& channelId,
    int limit,
    std::function<void(UserAutocompleteResult)> callback)
{
    const auto encoded = [](const QString& value) {
        return QString::fromLatin1(QUrl::toPercentEncoding(value));
    };

    QString url = QStringLiteral("users/autocomplete?name=")
        + encoded(name)
        + QStringLiteral("&limit=")
        + QString::number(std::max(1, limit));

    if (!teamId.isEmpty()) {
        url += QStringLiteral("&in_team=") + encoded(teamId);
        if (!channelId.isEmpty()) {
            // Mattermost requires in_team whenever in_channel is present.
            url += QStringLiteral("&in_channel=") + encoded(channelId);
        }
    }

    NetworkRequest request(backend.networkSession(), url);
    httpConnector.get(request, HttpResponseCallback(
        [this, callback = std::move(callback)](const QJsonDocument& doc) mutable {
            UserAutocompleteResult result;
            const QJsonObject object = doc.object();

            const auto appendUsers =
                [](const QJsonArray& array,
                   QVector<UserAutocompleteProfile>& destination) {
                destination.reserve(array.size());
                for (const QJsonValue& value : array) {
                    const QJsonObject user = value.toObject();
                    UserAutocompleteProfile profile;
                    profile.id = user.value(QStringLiteral("id")).toString();
                    profile.username =
                        user.value(QStringLiteral("username")).toString();
                    profile.firstName =
                        user.value(QStringLiteral("first_name")).toString();
                    profile.lastName =
                        user.value(QStringLiteral("last_name")).toString();
                    profile.nickname =
                        user.value(QStringLiteral("nickname")).toString();

                    if (!profile.id.isEmpty() && !profile.username.isEmpty()) {
                        destination.push_back(std::move(profile));
                    }
                }
            };

            appendUsers(object.value(QStringLiteral("users")).toArray(),
                        result.inChannel);
            appendUsers(object.value(QStringLiteral("out_of_channel")).toArray(),
                        result.outOfChannel);

            if (callback) {
                callback(std::move(result));
            }
        }));
}

void UserProfileService::ensureTeamMembers(BackendTeam& team,
                                           std::function<void()> callback)
{
    const auto userIds = std::make_shared<QStringList>();
    const auto fetchPage = std::make_shared<std::function<void(int)>>();

    *fetchPage = [this, &team, callback, userIds, fetchPage](int page) {
        NetworkRequest request(backend.networkSession(), 
            QStringLiteral("teams/") + team.id + QStringLiteral("/members?page=")
            + QString::number(page) + QStringLiteral("&per_page=")
            + QString::number(MembersPerPage));

        httpConnector.get(request, HttpResponseCallback(
            [this, &team, callback, userIds, fetchPage, page](const QJsonDocument& doc) {
                const QJsonArray members = doc.array();
                for (const auto& value : members) {
                    const QJsonObject object = value.toObject();
                    team.addMember(backend.getStorage(), object);
                    userIds->push_back(object.value(QStringLiteral("user_id")).toString());
                }

                if (members.size() == MembersPerPage) {
                    (*fetchPage)(page + 1);
                    return;
                }

                finishMemberProfiles(*userIds, callback);
            }));
    };

    (*fetchPage)(0);
}

void UserProfileService::finishMemberProfiles(const QStringList& userIds,
                                              std::function<void()> callback)
{
    const QStringList ids = uniqueNonEmptyIds(userIds);
    ensureUsers(ids, [this, ids, callback] {
        ensureStatuses(ids, callback);
    });
}

void UserProfileService::scheduleFlush()
{
    if (flushScheduled) {
        return;
    }

    flushScheduled = true;
    // Match Mattermost's missing-profile loader: wait briefly so dozens of
    // widgets/posts created in the same burst collapse into one /users/ids
    // request instead of several tiny requests.
    const auto generation = _profileGeneration;
    QTimer::singleShot(MissingProfilesWaitMs, this, [this, generation] {
        if (generation != _profileGeneration)
            return;
        flushScheduled = false;
        flushProfiles();
    });
}

void UserProfileService::flushProfiles()
{
    if (queuedUserIds.isEmpty()) {
        return;
    }

    QStringList batch;
    batch.reserve(std::min(
        MaxProfilesPerRequest, static_cast<int>(queuedUserIds.size())));
    auto it = queuedUserIds.begin();
    while (it != queuedUserIds.end() && static_cast<int>(batch.size()) < MaxProfilesPerRequest) {
        const QString userId = *it;
        it = queuedUserIds.erase(it);
        inFlightUserIds.insert(userId);
        batch.push_back(userId);
    }

    requestProfileBatch(batch, 0);
}

void UserProfileService::requestProfileBatch(const QStringList& userIds, int attempt)
{
    QJsonArray payload;
    for (const QString& userId : userIds) {
        payload.push_back(userId);
    }

    const quint64 generation = _profileGeneration;
    NetworkRequest request(backend.networkSession(), QStringLiteral("users/ids"));
    httpConnector.post(request, QByteArrayCreator(payload),
                       HttpResponseCallback(
        [this, userIds, attempt, generation](QVariant status, const QJsonDocument& doc) {
            if (generation != _profileGeneration) {
                return;
            }
            if (status.toInt() != QNetworkReply::NoError || !doc.isArray()) {
                // A transient HTTP/network error used to permanently resolve
                // every waiting post author to nullptr. Keep callbacks pending
                // across a few bounded, shared retries instead.
                if (attempt < 3) {
                    const int delayMs = 500 * (1 << attempt);
                    QTimer::singleShot(delayMs, this,
                        [this, userIds, attempt, generation] {
                            if (generation == _profileGeneration) {
                                requestProfileBatch(userIds, attempt + 1);
                            }
                        });
                    return;
                }
                for (const QString& userId : userIds) {
                    finishProfile(userId, nullptr);
                }
            } else {
                QSet<QString> returnedIds;
                for (const auto& value : doc.array()) {
                    const QJsonObject data = value.toObject();
                    if (data.value(QStringLiteral("id")).toString().isEmpty()) {
                        continue;
                    }
                    BackendUser* user = backend.getStorage().addUser(data);
                    if (!user) {
                        continue;
                    }
                    returnedIds.insert(user->id);
                    resolveReferences(*user);
                    finishProfile(user->id, user);
                }
                for (const QString& userId : userIds) {
                    if (!returnedIds.contains(userId)) {
                        finishProfile(userId, nullptr);
                    }
                }
            }

            if (!queuedUserIds.isEmpty()) {
                scheduleFlush();
            }
        }));

}

void UserProfileService::refreshKnownUsersSince(qint64 since)
{
    QStringList userIds;
    const auto& users = backend.getStorage().getAllUsers();
    userIds.reserve(static_cast<int>(users.size()));
    for (const auto& entry : users) {
        userIds.push_back(entry.first);
    }

    if (userIds.isEmpty()) {
        return;
    }

    // `since` is compared to server-side user update timestamps. The client
    // clock may not be perfectly synchronized with the server, so overlap the
    // window slightly. The endpoint still only considers our already-loaded
    // IDs and returns only changed profiles, making the overlap inexpensive.
    const qint64 safeSince = qMax<qint64>(
        0, since - ProfileReconnectClockSkewAllowanceMs);
    const QString sinceQuery = QString::number(static_cast<qlonglong>(safeSince));

    const auto pending = std::make_shared<QStringList>(std::move(userIds));
    const auto fetchNext = std::make_shared<std::function<void()>>();
    *fetchNext = [this, pending, fetchNext, sinceQuery] {
        if (pending->isEmpty()) {
            return;
        }

        QJsonArray payload;
        const int batchSize = std::min(
            MaxProfilesPerRequest, static_cast<int>(pending->size()));
        for (int i = 0; i < batchSize; ++i) {
            payload.push_back(pending->takeFirst());
        }

        NetworkRequest request(backend.networkSession(), 
            QStringLiteral("users/ids?since=") + sinceQuery);
        httpConnector.post(request, QByteArrayCreator(payload),
                           HttpResponseCallback([this, fetchNext](const QJsonDocument& doc) {
            for (const auto& value : doc.array()) {
                BackendUser* user = backend.getStorage().addUser(value.toObject());
                if (user) {
                    resolveReferences(*user);
                }
            }
            (*fetchNext)();
        }));
    };

    (*fetchNext)();
}

void UserProfileService::finishProfile(const QString& userId, const BackendUser* user)
{
    inFlightUserIds.remove(userId);
    const auto callbacks = waiters.take(userId);
    for (const auto& callback : callbacks) {
        if (callback) {
            callback(user);
        }
    }
}

void UserProfileService::resolveReferences(BackendUser& user)
{
    Storage& storage = backend.getStorage();

    // Keep an already-visible avatar fresh when a profile refresh tells us its
    // version changed. Profiles that have never needed an avatar remain lazy.
    if (!user.avatar.isNull() && user.avatar_picture_update != user.last_picture_update) {
        ensureAvatar(user);
    }

    if (BackendChannel* directChannel = storage.getDirectChannelByUserId(user.id)) {
        directChannel->display_name = user.getDisplayName();
        if (!storage.directChannels.members.contains(&user)) {
            storage.directChannels.members.push_back(&user);
        }
        emit directChannel->onUpdated();
    }

    for (auto teamIt = storage.teams.begin(); teamIt != storage.teams.end(); ++teamIt) {
        auto memberIt = teamIt->second.members.find(user.id);
        if (memberIt != teamIt->second.members.end()) {
            memberIt->user = &user;
        }
    }

    for (auto channelIt = storage.channels.begin(); channelIt != storage.channels.end(); ++channelIt) {
        BackendChannel* channel = channelIt.value();
        if (!channel) {
            continue;
        }

        auto memberIt = channel->members.find(user.id);
        if (memberIt != channel->members.end()) {
            memberIt->user = &user;
        }

        for (BackendPost& post : channel->posts) {
            if (!post.author && post.user_id == user.id) {
                post.author = &user;
            }
        }
        for (BackendPost& post : channel->pinnedPosts) {
            if (!post.author && post.user_id == user.id) {
                post.author = &user;
            }
        }
    }

    emit profileResolved(user.id);
}

} // namespace Mattermost
