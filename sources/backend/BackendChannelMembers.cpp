#include "Backend.h"

#include <memory>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QPointer>

#include "NetworkRequest.h"
#include "QByteArrayCreator.h"
#include "types/BackendChannel.h"
#include "types/BackendTeam.h"

namespace Mattermost {
namespace {

bool teamChannel(const BackendChannel& channel)
{
    return channel.delete_at == 0 && channel.team
        && (channel.type == BackendChannel::publicChannel
            || channel.type == BackendChannel::privateChannel);
}

} // namespace

void Backend::hasChannelPermissions(BackendChannel& channel,
                                    const QStringList& required,
                                    std::function<void(bool)> callback)
{
    resolveChannelPermissions(channel, [required, callback](const QSet<QString>& granted, bool) {
        for (const auto& permission : required) {
            if (!granted.contains(permission)) {
                callback(false);
                return;
            }
        }
        callback(!required.isEmpty());
    });
}

void Backend::checkPostingPermission(BackendChannel& channel,
                                     std::function<void(PostingPermission)> callback)
{
    const bool isPublic = channel.type == BackendChannel::publicChannel;
    resolveChannelPermissions(channel, [isPublic, callback](const QSet<QString>& granted, bool complete) {
        if (granted.contains(QStringLiteral("create_post"))
            || (isPublic && granted.contains(QStringLiteral("create_post_public")))) {
            callback(PostingPermission::Allowed);
        } else {
            callback(complete ? PostingPermission::Denied : PostingPermission::Unknown);
        }
    });
}

void Backend::resolveChannelPermissions(BackendChannel& channel,
    std::function<void(const QSet<QString>&, bool)> callback)
{
    if (!teamChannel(channel)) {
        callback({}, false);
        return;
    }

    struct RoleLookup {
        QStringList names;
        QStringList teamRoles;
        bool complete = false;
        int pending = 2;
    };
    auto state = std::make_shared<RoleLookup>();
    state->names = getLoginUser().roles.join(QLatin1Char(' ')).split(
        QLatin1Char(' '), Qt::SkipEmptyParts);
    state->teamRoles = state->names;
    state->complete = !state->names.isEmpty();
    const QString userId = getLoginUser().id;
    const QString host = networkSession().host();
    QPointer<Backend> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    const auto membershipLoaded =
        [guard, channelGuard, state, userId, host, callback]
        (bool team, QVariant status, const QJsonDocument& doc) {
        if (!guard || !channelGuard) return;
        if (status.toInt() == QNetworkReply::NoError && doc.isObject()
            && doc.object().value(QStringLiteral("user_id")).toString() == userId
            && doc.object().value(QStringLiteral("delete_at")).toDouble() == 0) {
            const auto roles = doc.object().value(QStringLiteral("roles")).toString()
                                   .split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (roles.isEmpty()) state->complete = false;
            state->names.append(roles);
            if (team) state->teamRoles.append(roles);
        } else {
            state->complete = false;
        }
        if (--state->pending != 0) return;
        if (guard->getLoginUser().id != userId || guard->networkSession().host() != host) {
            callback({}, false);
            return;
        }
        state->names.removeDuplicates();
        if (state->names.isEmpty()) {
            callback({}, false);
            return;
        }
        // Membership responses contain the effective scheme/custom role names.
        // Resolve their current server permissions instead of assuming that an
        // admin flag (or a built-in role name) grants membership management.
        QJsonArray names;
        for (const QString& name : std::as_const(state->names)) names.append(name);
        NetworkRequest request(guard->networkSession(), QStringLiteral("roles/names"));
        guard->httpConnector.post(request, names, HttpResponseCallback(
            [guard, channelGuard, userId, host, state, callback]
            (QVariant roleStatus, const QJsonDocument& roles) {
            if (!guard || !channelGuard) return;
            QSet<QString> granted;
            auto missing = state->names;
            if (guard->getLoginUser().id == userId && guard->networkSession().host() == host
                && teamChannel(*channelGuard)
                && roleStatus.toInt() == QNetworkReply::NoError && roles.isArray()) {
                for (const QJsonValue& value : roles.array()) {
                    const auto role = value.toObject();
                    const QString name = role.value(QStringLiteral("name")).toString();
                    if (!missing.contains(name) || !role.value(QStringLiteral("permissions")).isArray()
                        || role.value(QStringLiteral("delete_at")).toDouble() != 0) {
                        continue;
                    }
                    missing.removeOne(name);
                    for (const QJsonValue& permission :
                         role.value(QStringLiteral("permissions")).toArray()) {
                        if (!permission.isString()) {
                            state->complete = false;
                            continue;
                        }
                        // The public-channel fallback is a team-scoped permission.
                        if (permission.toString() == QStringLiteral("create_post_public")
                            && !state->teamRoles.contains(name)) continue;
                        granted.insert(permission.toString());
                    }
                }
            }
            callback(granted, state->complete && missing.isEmpty());
        }));
    };
    NetworkRequest channelRequest(_networkSession, QStringLiteral("channels/") + channel.id
        + QStringLiteral("/members/") + userId);
    httpConnector.get(channelRequest, HttpResponseCallback(
        [membershipLoaded](QVariant status, const QJsonDocument& doc) { membershipLoaded(false, status, doc); }));
    NetworkRequest teamRequest(_networkSession, QStringLiteral("teams/") + channel.team->id
        + QStringLiteral("/members/") + userId);
    httpConnector.get(teamRequest, HttpResponseCallback(
        [membershipLoaded](QVariant status, const QJsonDocument& doc) { membershipLoaded(true, status, doc); }));
}

void Backend::canAddChannelMembers(BackendChannel& channel,
                                   std::function<void(bool)> callback)
{
    const QString membersPermission = channel.type == BackendChannel::publicChannel
        ? QStringLiteral("manage_public_channel_members")
        : QStringLiteral("manage_private_channel_members");
    hasChannelPermissions(channel, {membersPermission}, std::move(callback));
}

void Backend::canEditChannelProperties(BackendChannel& channel, std::function<void(bool)> callback)
{
    const QString permission = channel.type == BackendChannel::publicChannel
        ? QStringLiteral("manage_public_channel_properties")
        : QStringLiteral("manage_private_channel_properties");
    hasChannelPermissions(channel, {permission}, std::move(callback));
}

void Backend::canManageChannelRoles(BackendChannel& channel,
                                    std::function<void(bool)> callback)
{
    const QString membersPermission = channel.type == BackendChannel::publicChannel
        ? QStringLiteral("manage_public_channel_members")
        : QStringLiteral("manage_private_channel_members");
    hasChannelPermissions(channel,
                          {membersPermission, QStringLiteral("manage_channel_roles")},
                          std::move(callback));
}

void Backend::setChannelMemberAdmin(BackendChannel& channel,
                                    const QString& userId,
                                    bool admin,
                                    StatusUpdateResult callback)
{
    if (!teamChannel(channel) || userId.isEmpty()
        || !channel.members.contains(userId)) {
        if (callback) {
            callback(false, tr("Invalid channel member."));
        }
        return;
    }

    const QString channelId = channel.id;
    const QString currentUserId = getLoginUser().id;
    const QString host = networkSession().host();
    QPointer<Backend> backendGuard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    const auto fail = [callback](const QJsonDocument& doc, const QNetworkReply& reply) {
        const QString message = doc.object().value(QStringLiteral("message")).toString();
        if (callback) {
            callback(false, !message.isEmpty() ? message
                : reply.errorString().isEmpty()
                    ? QObject::tr("Could not change the channel member's role.")
                    : reply.errorString());
        }
    };

    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channelId
                           + QStringLiteral("/members/") + userId
                           + QStringLiteral("/schemeRoles"));
    const QJsonObject body {
        {QStringLiteral("scheme_user"), true},
        {QStringLiteral("scheme_admin"), admin}
    };
    httpConnector.put(request, body, HttpResponseCallback(
        [backendGuard, channelGuard, channelId, userId, admin, currentUserId,
         host, callback = std::move(callback), fail]
        (const QJsonDocument& response, const QNetworkReply& reply) {
        if (!backendGuard || !channelGuard
            || backendGuard->getLoginUser().id != currentUserId
            || backendGuard->networkSession().host() != host) {
            return;
        }
        const int code = reply.attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply.error() != QNetworkReply::NoError || code < 200 || code >= 300) {
            fail(response, reply);
            return;
        }

        // PUT returns only {"status":"OK"}, not the updated member.
        // Read it back before updating the canonical role and the row.
        NetworkRequest getMember(backendGuard->networkSession(), QStringLiteral("channels/") + channelId
                                 + QStringLiteral("/members/") + userId);
        backendGuard->httpConnector.get(getMember, HttpResponseCallback(
            [backendGuard, channelGuard, channelId, userId, admin, currentUserId,
             host, callback](const QJsonDocument& memberDoc,
                             const QNetworkReply& memberReply) {
            if (!backendGuard || !channelGuard
                || backendGuard->getLoginUser().id != currentUserId
                || backendGuard->networkSession().host() != host) {
                return;
            }
            const QJsonObject member = memberDoc.object();
            if (memberReply.error() != QNetworkReply::NoError
                || member.value(QStringLiteral("channel_id")).toString() != channelId
                || member.value(QStringLiteral("user_id")).toString() != userId
                || member.value(QStringLiteral("scheme_admin")).toBool() != admin) {
                if (callback) {
                    callback(false, QObject::tr(
                        "The server did not confirm the updated channel role."));
                }
                return;
            }
            channelGuard->addMember(backendGuard->getStorage(), member);
            if (callback) {
                callback(true, {});
            }
        }));
    }));
}

void Backend::addChannelMember(BackendChannel& channel, const QString& userId,
                               StatusUpdateResult callback)
{
    if (!teamChannel(channel) || userId.isEmpty()) {
        callback(false, tr("Invalid channel member."));
        return;
    }
    NetworkRequest request(_networkSession, QStringLiteral("channels/") + channel.id + QStringLiteral("/members"));
    const QJsonObject payload {{QStringLiteral("user_id"), userId}};
    const QString channelId = channel.id;
    QPointer<Backend> guard(this);
    QPointer<BackendChannel> channelGuard(&channel);
    httpConnector.post(request, payload, HttpResponseCallback(
        [guard, channelGuard, channelId, userId, callback = std::move(callback)]
        (const QJsonDocument& doc, const QNetworkReply& reply) {
        if (!guard || !channelGuard) return;
        const QJsonObject member = doc.object();
        if (reply.error() != QNetworkReply::NoError) {
            const QString message = member.value(QStringLiteral("message")).toString();
            callback(false, message.isEmpty() ? reply.errorString() : message);
            return;
        }
        if (member.value(QStringLiteral("channel_id")).toString() != channelId
            || member.value(QStringLiteral("user_id")).toString() != userId) {
            callback(false, QObject::tr("The server returned an invalid channel member."));
            return;
        }
        channelGuard->addMember(guard->getStorage(), member);
        if (const BackendUser* user = guard->getStorage().getUserById(userId)) {
            emit channelGuard->onUserAdded(*user);
        }
        callback(true, {});
    }));
}

void Backend::addChannelMembers(BackendChannel& channel, QStringList userIds,
                                QObject& receiver,
                                std::function<void(const QString&)> added,
                                StatusUpdateResult finished)
{
    if (_sessionEndingNotified || !teamChannel(channel) || &channel.storage != &getStorage()) {
        if (finished) finished(false, tr("Invalid channel member."));
        return;
    }

    struct Batch : std::enable_shared_from_this<Batch> {
        QPointer<Backend> backend;
        QPointer<BackendChannel> channel;
        QPointer<QObject> receiver;
        QStringList queue;
        std::function<void(const QString&)> added;
        StatusUpdateResult finished;

        bool active() const
        {
            return backend && channel && receiver && !backend->_sessionEndingNotified;
        }

        void next()
        {
            if (!active()) return;
            if (queue.isEmpty()) {
                if (finished) finished(true, {});
                return;
            }
            const auto id = queue.takeFirst();
            auto self = shared_from_this();
            backend->addChannelMember(*channel, id, [self, id](bool success, const QString& error) {
                if (!self->active()) return;
                if (!success) {
                    if (self->finished) self->finished(false, error);
                    return;
                }
                if (self->added) self->added(id);
                self->next();
            });
        }
    };

    userIds.removeAll(QString());
    userIds.removeDuplicates();
    auto batch = std::make_shared<Batch>();
    batch->backend = this;
    batch->channel = &channel;
    batch->receiver = &receiver;
    batch->queue = std::move(userIds);
    batch->added = std::move(added);
    batch->finished = std::move(finished);
    batch->next();
}

} // namespace Mattermost
