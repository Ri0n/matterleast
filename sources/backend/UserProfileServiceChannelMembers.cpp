/**
 * @file UserProfileServiceChannelMembers.cpp
 * @brief Paged channel-member primitives for virtualized member lists.
 */

#include "UserProfileService.h"

#include <algorithm>

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSet>
#include <QJsonObject>
#include <QPointer>

#include "backend/Backend.h"
#include "backend/NetworkRequest.h"
#include "backend/QByteArrayCreator.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "backend/Storage.h"

namespace Mattermost {

void UserProfileService::queryChannelMemberCount(
    BackendChannel& channel,
    std::function<void(int)> callback)
{
    if (channel.member_count >= 0) {
        if (callback) {
            callback(channel.member_count);
        }
        return;
    }

    QPointer<BackendChannel> channelGuard(&channel);
    NetworkRequest request(backend.networkSession(), 
        QStringLiteral("channels/") + channel.id + QStringLiteral("/stats"));
    httpConnector.get(request, HttpResponseCallback(
        [channelGuard, callback = std::move(callback)](
            const QJsonDocument& doc) mutable {
            if (!channelGuard) {
                return;
            }
            channelGuard->member_count = std::max(0,
                doc.object().value(QStringLiteral("member_count")).toInt());
            if (callback) {
                callback(channelGuard->member_count);
            }
        }));
}

void UserProfileService::loadChannelMembersPage(
    BackendChannel& channel,
    int page,
    int perPage,
    std::function<void(QStringList)> callback)
{
    if (page < 0 || perPage <= 0) {
        if (callback) {
            callback({});
        }
        return;
    }

    QPointer<BackendChannel> channelGuard(&channel);
    QPointer<UserProfileService> guard(this);
    const auto generation = _profileGeneration;
    // /channels/{id}/members has no alphabetical ordering contract.
    // /users?in_channel uses username ASC by default, across all pages.
    // The API rejects sort=display_name for a channel and sort=username.
    NetworkRequest request(backend.networkSession(),
        QStringLiteral("users?in_channel=") + channel.id
        + QStringLiteral("&page=") + QString::number(page)
        + QStringLiteral("&per_page=") + QString::number(perPage));

    httpConnector.get(request, HttpResponseCallback(
        [guard, channelGuard, generation, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc) mutable {
            if (!guard || !channelGuard || generation != guard->_profileGeneration
                || status.toInt() != QNetworkReply::NoError || !doc.isArray()) {
                if (callback)
                    callback({});
                return;
            }

            QStringList userIds;
            userIds.reserve(doc.array().size());
            for (const auto& value : doc.array()) {
                auto* user = guard->backend.getStorage().addUser(value.toObject());
                if (!user)
                    continue;
                guard->resolveReferences(*user);
                userIds.push_back(user->id);
            }
            if (userIds.isEmpty()) {
                if (callback)
                    callback({});
                return;
            }

            // The ordered user page has profiles, not membership roles.
            // Refresh the exact same IDs in one batch, including cached roles.
            guard->loadChannelMemberRolesByIds(*channelGuard, userIds,
                [guard, channelGuard, generation, userIds, callback = std::move(callback)]() mutable {
                    if (!guard || !channelGuard || generation != guard->_profileGeneration) {
                        if (callback)
                            callback({});
                        return;
                    }
                    if (callback)
                        callback(userIds);
                    if (guard)
                        guard->ensureStatuses(userIds);
                }, true);
        }));
}

void UserProfileService::loadChannelMemberRolesByIds(
    BackendChannel& channel,
    const QStringList& userIds,
    std::function<void()> callback,
    bool refresh)
{
    QJsonArray pendingIds;
    QSet<QString> seen;
    for (const QString& userId : userIds) {
        if (userId.isEmpty() || seen.contains(userId)) {
            continue;
        }
        seen.insert(userId);
        if (refresh || !channel.members.contains(userId)) {
            pendingIds.append(userId);
        }
    }
    if (pendingIds.isEmpty()) {
        if (callback) {
            callback();
        }
        return;
    }

    QPointer<BackendChannel> channelGuard(&channel);
    QPointer<UserProfileService> guard(this);
    const auto generation = _profileGeneration;
    NetworkRequest request(backend.networkSession(), QStringLiteral("channels/") + channel.id
                           + QStringLiteral("/members/ids"));
    httpConnector.post(request, QByteArrayCreator(pendingIds), HttpResponseCallback(
        [guard, channelGuard, generation, seen, callback = std::move(callback)](
            QVariant status, const QJsonDocument& doc) mutable {
            if (guard && channelGuard && generation == guard->_profileGeneration
                && status.toInt() == QNetworkReply::NoError && doc.isArray()) {
                for (const QJsonValue& value : doc.array()) {
                    const QJsonObject member = value.toObject();
                    const QString userId = member.value(
                        QStringLiteral("user_id")).toString();
                    if (seen.contains(userId)
                        && member.value(QStringLiteral("channel_id")).toString()
                               == channelGuard->id) {
                        channelGuard->addMember(guard->backend.getStorage(), member);
                    }
                }
            }
            if (callback) {
                callback();
            }
        }));
}

} // namespace Mattermost
