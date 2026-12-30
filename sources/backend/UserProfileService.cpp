/**
 * @file UserProfileService.cpp
 * @brief Lazy, batched Mattermost user profile loading.
 */

#include "backend/PersonSearch.h"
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

// Collect owning documents in spelling order so network timing cannot
// reorder results or make a transliteration win over an original match.
template<class Send, class Finish>
void searchSpellings(const QString& query, Send send, Finish finish)
{
    const auto terms = PersonSearch::spellings(query, 3);
    struct Batch {
        QVector<QJsonDocument> replies;
        int pending = 0;
    };
    auto batch = std::make_shared<Batch>();
    batch->replies.resize(terms.size());
    batch->pending = int(terms.size());
    for (int i = 0; i < terms.size(); ++i) {
        send(terms.at(i), HttpResponseCallback(
            [batch, i, finish](QVariant error, const QJsonDocument& doc) {
                if (error.toInt() == QNetworkReply::NoError) batch->replies[i] = doc;
                if (--batch->pending == 0) finish(batch->replies);
            }));
    }
}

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

        usernameFailures.clear();
        profileFailures.clear();
        statusFailures.clear();
        const qint64 since = disconnectedAt;
        disconnectedAt = 0;
        refreshPresence();
        refreshKnownUsersSince(since);
    });
}

void UserProfileService::invalidatePendingWork()
{
    ++_profileGeneration;
    queuedUserIds.clear();
    inFlightUserIds.clear();
    sidebarGroupTitles.clear();
    waiters.clear();
    usernameWaiters.clear();
    usernameFailures.clear();
    profileFailures.clear();
    statusFailures.clear();
    statusBusy = false;
    queuedStatuses.clear();
    statusWaiters.clear();
    disconnectedAt = 0;
    flushScheduled = false;
}

void UserProfileService::clear()
{
    invalidatePendingWork();
    httpConnector.reset();

    // The live category fetch batches the visible DM peers. Startup must
    // not query every cached user before the server confirms membership.
    const auto generation = _profileGeneration;
    QTimer::singleShot(0, this, [this, generation] {
        const auto* user = backend.getStorage().loginUser;
        if (generation != _profileGeneration || !user || user->id.isEmpty()) {
            return;
        }
        ensureStatuses({user->id});
    });
}

void UserProfileService::refreshPresence()
{
    // Availability is independent of profile update_at. Peers can go
    // offline during an event gap without changing their profiles.
    const auto& storage = backend.getStorage();
    QStringList ids;
    for (const auto& entry : storage.getAllUsers()) {
        if (entry.second.isLoginUser || !entry.second.status.isEmpty()
            || storage.getDirectChannelByUserId(entry.first))
            ids.append(entry.first);
    }
    ensureStatuses(ids);
}

void UserProfileService::ensureUser(const QString& userId,
                                    std::function<void(const BackendUser*)> callback, bool retryNow)
{
    if (userId.isEmpty()) {
        if (callback) {
            callback(nullptr);
        }
        return;
    }

    if (auto* user = backend.getStorage().getUserById(userId); user && !user->cachedSidebarProfile) {
        if (callback) {
            callback(user);
        }
        return;
    }

    if (retryNow)
        profileFailures.remove(userId);
    if (profileFailures.active(userId)) {
        if (callback) callback(nullptr);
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
        if (callback) callback(nullptr);
        return;
    }
    if (const auto* user = backend.getStorage().getUserByUsername(username)) {
        if (callback) callback(user);
        return;
    }

    requestUserByUsername(username, std::move(callback));
}

void UserProfileService::requestUserByUsername(
    const QString& username, std::function<void(const BackendUser*)> callback)
{
    const auto key = username.toLower();
    if (usernameFailures.active(key)) {
        if (callback) callback(nullptr);
        return;
    }
    auto pending = usernameWaiters.find(key);
    if (pending != usernameWaiters.end()) {
        if (callback) pending->push_back(std::move(callback));
        return;
    }
    usernameWaiters.insert(key, {});
    if (callback) usernameWaiters[key].push_back(std::move(callback));

    const auto generation = _profileGeneration;
    NetworkRequest request(backend.networkSession(),
        QStringLiteral("users/username/") + QString::fromLatin1(QUrl::toPercentEncoding(key)));
    httpConnector.get(request, HttpResponseCallback(
        [this, key, generation](QVariant, QByteArray data, const QNetworkReply& reply) {
            if (generation != _profileGeneration)
                return;
            const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto object = QJsonDocument::fromJson(data).object();
            BackendUser* user = nullptr;
            if (reply.error() == QNetworkReply::NoError && status >= 200 && status < 300
                && !object.value(QStringLiteral("id")).toString().isEmpty()
                && object.value(QStringLiteral("username")).toString().compare(key, Qt::CaseInsensitive) == 0) {
                user = backend.getStorage().addUser(object);
            }
            const auto callbacks = usernameWaiters.take(key);
            const QPointer<UserProfileService> guard(this);
            const QPointer<BackendUser> resolved(user);
            if (user) {
                usernameFailures.remove(key);
                resolveReferences(*user);
            } else {
                // Avoid request storms when an unresolved token rematerializes.
                usernameFailures.record(key, (status == 403 || status == 404) ? 300000 : 15000);
            }
            for (const auto& current : callbacks) {
                if (!guard || guard->_profileGeneration != generation)
                    return;
                if (current) current(resolved.data());
            }
        }));
}

QVariantList UserProfileService::profileAttributes(const QJsonArray& fields, const QJsonObject& values)
{
    struct Row { double order; QVariantMap data; };
    QVector<Row> rows;
    for (const auto& entry : fields) {
        const auto field = entry.toObject();
        const auto id = field.value(QStringLiteral("id")).toString();
        const auto attrs = field.value(QStringLiteral("attrs")).toObject();
        const auto visibility = attrs.value(QStringLiteral("visibility")).toString();
        if (id.isEmpty() || field.value(QStringLiteral("delete_at")).toDouble() != 0
            || visibility == QLatin1String("hidden"))
            continue;
        auto label = attrs.value(QStringLiteral("display_name")).toString();
        if (label.isEmpty())
            label = field.value(QStringLiteral("name")).toString();
        if (label.isEmpty())
            continue;
        const auto raw = values.value(id);
        const auto type = field.value(QStringLiteral("type")).toString();
        const auto options = attrs.value(QStringLiteral("options")).toArray();
        const bool selectable = type == QLatin1String("select") || type == QLatin1String("multiselect")
            || type == QLatin1String("ranked") || type == QLatin1String("hierarchical");
        const auto display = [&options, selectable](const QJsonValue& value) {
            if (!value.isString())
                return QString();
            const auto text = value.toString();
            if (selectable) {
                for (const auto& item : options) {
                    const auto option = item.toObject();
                    if (option.value(QStringLiteral("id")).toString() == text)
                        return option.value(QStringLiteral("name")).toString();
                }
            }
            return text;
        };
        QStringList items;
        if (raw.isArray()) {
            for (const auto& value : raw.toArray()) {
                const auto text = display(value);
                if (!text.isEmpty()) items.append(text);
            }
        } else {
            const auto text = display(raw);
            if (!text.isEmpty()) items.append(text);
        }
        if (items.isEmpty() && visibility != QLatin1String("always"))
            continue;
        rows.append({attrs.value(QStringLiteral("sort_order")).toDouble(),
            {{QStringLiteral("label"), label}, {QStringLiteral("value"), items.join(QStringLiteral(", "))},
             {QStringLiteral("type"), type}}});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.order < b.order; });
    QVariantList result;
    for (const auto& row : rows)
        result.append(row.data);
    return result;
}

void UserProfileService::retrieveProfileAttributes(const QString& userId,
                                                   std::function<void(QVariantList)> callback)
{
    if (userId.isEmpty() || backend.networkSession().retired())
        return;
    const auto generation = _profileGeneration;
    NetworkRequest fields(backend.networkSession(), QStringLiteral("custom_profile_attributes/fields"));
    httpConnector.get(fields, HttpResponseCallback(
        [this, generation, userId, callback = std::move(callback)](QVariant status, const QJsonDocument& doc) {
            if (generation != _profileGeneration || backend.networkSession().retired())
                return;
            if (status.toInt() != QNetworkReply::NoError || !doc.isArray() || doc.array().isEmpty()) {
                if (callback) callback({});
                return;
            }
            NetworkRequest request(backend.networkSession(), QStringLiteral("users/")
                + QString::fromLatin1(QUrl::toPercentEncoding(userId)) + QStringLiteral("/custom_profile_attributes"));
            httpConnector.get(request, HttpResponseCallback(
                [this, generation, fields = doc.array(), callback](QVariant valueStatus, const QJsonDocument& values) {
                    if (generation != _profileGeneration || backend.networkSession().retired() || !callback)
                        return;
                    callback(valueStatus.toInt() == QNetworkReply::NoError && values.isObject()
                        ? profileAttributes(fields, values.object()) : QVariantList{});
                }));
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

void UserProfileService::ensureStatuses(const QStringList& userIds,
                                        std::function<void()> callback)
{
    // One waiter per caller, shared across all requested IDs and pages.
    std::shared_ptr<int> remaining;
    for (const auto& id : uniqueNonEmptyIds(userIds)) {
        auto* user = backend.getStorage().getUserById(id);
        if (!user || statusFailures.active(id))
            continue;
        if (!statusWaiters.contains(id)) {
            // Capture before the batching delay. A realtime update during
            // either the delay or the HTTP request must win.
            queuedStatuses.insert(id, ++user->statusRevision);
        }
        auto& waitersForId = statusWaiters[id];
        if (callback) {
            if (!remaining)
                remaining = std::make_shared<int>(0);
            ++*remaining;
            waitersForId.append([remaining, callback] {
                if (--*remaining == 0)
                    callback();
            });
        }
    }
    if (callback && !remaining) {
        callback();
        return;
    }
    if (!statusBusy && !queuedStatuses.isEmpty()) {
        statusBusy = true;
        const auto generation = _profileGeneration;
        QTimer::singleShot(50, this, [this, generation] {
            if (generation == _profileGeneration)
                flushStatuses();
        });
    }
}

void UserProfileService::flushStatuses()
{
    if (queuedStatuses.isEmpty()) {
        statusBusy = false;
        return;
    }
    QJsonArray payload;
    QHash<QString, quint64> revisions;
    while (!queuedStatuses.isEmpty() && payload.size() < MaxStatusesPerRequest) {
        const auto it = queuedStatuses.begin();
        payload.append(it.key());
        revisions.insert(it.key(), it.value());
        queuedStatuses.erase(it);
    }

    NetworkRequest request(backend.networkSession(), QStringLiteral("users/status/ids"));
    httpConnector.post(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, generation = _profileGeneration, revisions = std::move(revisions)](
            QVariant error, const QJsonDocument& doc) {
        if (generation != _profileGeneration)
            return;
        const QPointer<UserProfileService> guard(this);
        QSet<QString> received;
        if (error.toInt() == QNetworkReply::NoError) {
            for (const auto& value : doc.array()) {
                const auto object = value.toObject();
                const auto id = object.value(QStringLiteral("user_id")).toString();
                const auto status = object.value(QStringLiteral("status")).toString();
                auto* user = backend.getStorage().getUserById(id);
                if (!user || !revisions.contains(id) || user->statusRevision != revisions.value(id)
                    || status.isEmpty())
                    continue;
                received.insert(id);
                user->lastActivity = object.value(QStringLiteral("last_activity_at")).toVariant().toULongLong();
                if (user->status != status) {
                    user->status = status;
                    emit user->onStatusChanged();
                    if (!guard || generation != _profileGeneration)
                        return;
                }
            }
        }
        for (auto it = revisions.cbegin(); it != revisions.cend(); ++it) {
            const auto* user = backend.getStorage().getUserById(it.key());
            if (user && user->statusRevision == it.value() && !received.contains(it.key()))
                statusFailures.record(it.key());
            const auto callbacks = statusWaiters.take(it.key());
            for (const auto& complete : callbacks) {
                complete();
                if (!guard || generation != _profileGeneration)
                    return;
            }
        }
        flushStatuses();
    }));
}

bool UserProfileService::matchesUserSearch(const BackendUser& user, const QString& term)
{
    const auto display = user.getDisplayName(false);
    for (const auto& spelling : PersonSearch::local(term)) {
        if (spelling.isEmpty() || display.contains(spelling, Qt::CaseInsensitive)
            || user.serverDisplayName().contains(spelling, Qt::CaseInsensitive)
            || user.username.contains(spelling, Qt::CaseInsensitive)
            || user.nickname.contains(spelling, Qt::CaseInsensitive)
            || user.email.contains(spelling, Qt::CaseInsensitive)) return true;
    }
    return false;
}

void UserProfileService::resolveDirectoryLogins(const QStringList& logins,
                                                 std::function<void(QStringList)> done)
{
    if (logins.isEmpty() || logins.size() > 10) return;
    const auto generation = _profileGeneration;
    NetworkRequest request(backend.networkSession(), QStringLiteral("users/usernames"));
    httpConnector.post(request, QByteArrayCreator(QJsonArray::fromStringList(logins)),
        HttpResponseCallback([this, generation, logins, done](const QJsonDocument& doc) {
            if (generation != _profileGeneration) return;
            QStringList ids;
            for (const auto& value : doc.array()) {
                const auto obj = value.toObject();
                if (obj.value("id").toString().isEmpty() || obj.value("delete_at").toDouble() != 0
                    || obj.value("is_bot").toBool()
                    || !logins.contains(obj.value("username").toString(), Qt::CaseInsensitive)) continue;
                if (auto* user = backend.getStorage().addUser(obj)) {
                    ids.append(user->id);
                    resolveReferences(*user);
                }
            }
            done(ids);
        }));
}

void UserProfileService::searchUsers(
    const UserSearchOptions& options,
    std::function<void(QVector<const BackendUser*>)> callback)
{
    QJsonObject payload {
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

    const auto send = [&](const QString& term, HttpResponseCallback receive) {
        payload.insert(QStringLiteral("term"), term);
        NetworkRequest request(backend.networkSession(), QStringLiteral("users/search"));
        httpConnector.post(request, QByteArrayCreator(payload), std::move(receive));
    };
    searchSpellings(options.term, send,
        [guard = QPointer<UserProfileService>(this), generation = _profileGeneration,
         limit = std::max(1, options.limit), callback = std::move(callback)](const QVector<QJsonDocument>& replies) {
            if (!guard || guard->_profileGeneration != generation) return;
            QVector<const BackendUser*> users;
            QSet<QString> seen;
            for (const auto& reply : replies) {
                for (const auto& value : reply.array()) {
                    if (users.size() >= limit) break;
                    const auto object = value.toObject();
                    const auto id = object.value(QStringLiteral("id")).toString();
                    if (id.isEmpty() || seen.contains(id)) continue;
                    auto* user = guard->backend.getStorage().addUser(object);
                    if (!user) continue;
                    seen.insert(id);
                    users.append(user);
                    guard->resolveReferences(*user);
                    if (!guard || guard->_profileGeneration != generation) return;
                }
            }
            if (callback) callback(std::move(users));
        });
}

void UserProfileService::searchChannelMembershipCandidates(
    UserSearchOptions options, std::function<void(ChannelMembershipSearchResult)> callback)
{
    if (!callback) return;
    if (options.notInChannelId.isEmpty()) {
        callback({});
        return;
    }
    struct State {
        ChannelMembershipSearchResult result;
        QSet<QString> seen;
        int pending = 2;
    };
    auto state = std::make_shared<State>();
    const auto generation = _profileGeneration;
    const QPointer<UserProfileService> guard(this);
    const auto receive = [guard, generation, state, callback = std::move(callback)](
                             bool members, QVector<const BackendUser*> users) {
        if (!guard || guard->_profileGeneration != generation) return;
        for (const auto* user : users) {
            if (!user) continue;
            if (members) state->result.memberIds.insert(user->id);
            if (state->seen.contains(user->id)) continue;
            state->seen.insert(user->id);
            state->result.users.push_back(user);
        }
        if (--state->pending == 0) callback(std::move(state->result));
    };
    searchUsers(options, [receive](QVector<const BackendUser*> users) {
        receive(false, std::move(users));
    });
    options.inChannelId = options.notInChannelId;
    options.notInChannelId.clear();
    searchUsers(options, [receive](QVector<const BackendUser*> users) {
        receive(true, std::move(users));
    });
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

    QString suffix = QStringLiteral("&limit=") + QString::number(std::max(1, limit));
    if (!teamId.isEmpty()) {
        suffix += QStringLiteral("&in_team=") + encoded(teamId);
        if (!channelId.isEmpty())
            suffix += QStringLiteral("&in_channel=") + encoded(channelId);
    }
    const auto send = [&](const QString& term, HttpResponseCallback receive) {
        const auto url = QStringLiteral("users/autocomplete?name=") + encoded(term) + suffix;
        NetworkRequest request(backend.networkSession(), url);
        httpConnector.get(request, std::move(receive));
    };
    searchSpellings(name, send,
        [guard = QPointer<UserProfileService>(this), generation = _profileGeneration,
         limit = std::max(1, limit), callback = std::move(callback)](const QVector<QJsonDocument>& replies) {
            if (!guard || guard->_profileGeneration != generation || !callback) return;
            UserAutocompleteResult result;
            QSet<QString> seen;
            // Preserve membership tiers across spellings, even when the same
            // user is present in more than one server response.
            const auto append = [&](const QString& key, QVector<UserAutocompleteProfile>& destination) {
                for (const auto& reply : replies) {
                    if (!reply.isObject()) continue;
                    result.success = true;
                    for (const auto& value : reply.object().value(key).toArray()) {
                        if (destination.size() >= limit) return;
                        const auto user = value.toObject();
                        UserAutocompleteProfile profile;
                        profile.id = user.value(QStringLiteral("id")).toString();
                        profile.username = user.value(QStringLiteral("username")).toString();
                        if (profile.id.isEmpty() || profile.username.isEmpty() || seen.contains(profile.id))
                            continue;
                        seen.insert(profile.id);
                        profile.firstName = user.value(QStringLiteral("first_name")).toString();
                        profile.lastName = user.value(QStringLiteral("last_name")).toString();
                        profile.nickname = user.value(QStringLiteral("nickname")).toString();
                        destination.append(std::move(profile));
                    }
                }
            };
            append(QStringLiteral("users"), result.inChannel);
            append(QStringLiteral("out_of_channel"), result.outOfChannel);
            callback(std::move(result));
        });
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
            const bool failed = status.toInt() != QNetworkReply::NoError || !doc.isArray();
            QSet<QString> returnedIds;
            if (!failed) {
                for (const auto& value : doc.array()) {
                    const QJsonObject data = value.toObject();
                    const auto id = data.value(QStringLiteral("id")).toString();
                    if (!userIds.contains(id) || returnedIds.contains(id))
                        continue;
                    if (auto* user = backend.getStorage().addUser(data)) {
                        returnedIds.insert(id);
                        resolveReferences(*user);
                        finishProfile(id, user);
                    }
                }
            }

            // A successful batch can omit a recently seen author. Retry only
            // missing IDs once, keeping concurrent views on the same request.
            // Transport failures retain their longer bounded retry budget.
            QStringList retry;
            for (const auto& id : userIds) {
                if (returnedIds.contains(id))
                    continue;
                auto* user = backend.getStorage().getUserById(id);
                if (user && !user->cachedSidebarProfile)
                    finishProfile(id, user);
                else if (attempt < (failed ? 3 : 1))
                    retry.append(id);
                else
                    finishProfile(id, nullptr);
            }
            if (!retry.isEmpty()) {
                QTimer::singleShot(500 * (1 << attempt), this, [this, retry, attempt, generation] {
                    if (generation == _profileGeneration)
                        requestProfileBatch(retry, attempt + 1);
                });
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
    const auto generation = _profileGeneration;
    *fetchNext = [this, pending, generation, sinceQuery, next = std::weak_ptr(fetchNext)] {
        if (generation != _profileGeneration)
            return;
        if (pending->isEmpty()) {
            for (auto* channel : backend.getStorage().channels) {
                if (channel && sidebarGroupTitles.contains(channel))
                    channel->refreshGroupDisplayName();
            }
            return;
        }

        QJsonArray payload;
        const int batchSize = std::min(MaxProfilesPerRequest, static_cast<int>(pending->size()));
        for (int i = 0; i < batchSize; ++i)
            payload.push_back(pending->takeFirst());

        NetworkRequest request(backend.networkSession(), QStringLiteral("users/ids?since=") + sinceQuery);
        httpConnector.post(request, QByteArrayCreator(payload),
                           HttpResponseCallback([this, generation, next = next.lock()](const QJsonDocument& doc) {
            if (generation != _profileGeneration)
                return;
            for (const auto& value : doc.array()) {
                const auto data = value.toObject();
                const auto id = data.value("id").toString();
                if (!backend.getStorage().getUserById(id))
                    continue;
                if (auto* user = backend.getStorage().addUser(data))
                    resolveReferences(*user);
            }
            (*next)();
        }));
    };

    (*fetchNext)();
}

void UserProfileService::finishProfile(const QString& userId, const BackendUser* user)
{
    inFlightUserIds.remove(userId);
    if (!user)
        profileFailures.record(userId);
    const auto callbacks = waiters.take(userId);
    for (const auto& callback : callbacks) {
        if (callback) {
            callback(user);
        }
    }
}

void UserProfileService::resolveReferences(BackendUser& user)
{
    profileFailures.remove(user.id);
    Storage& storage = backend.getStorage();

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

        for (const auto& handle : channel->posts) {
            BackendPost& post = *handle;
            if (!post.author && post.user_id == user.id) {
                post.author = &user;
            }
        }
        for (const auto& post : channel->pinnedPosts) {
            if (post && !post->author && post->user_id == user.id) {
                post->author = &user;
            }
        }
    }

    emit profileResolved(user.id);
}

} // namespace Mattermost
