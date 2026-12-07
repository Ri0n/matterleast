/**
 * @file ConversationsManagerDirectConversations.cpp
 * @brief Reconcile realtime direct/group messages with sidebar visibility preferences.
 */

#include "ConversationsManager.h"

#include <algorithm>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPointer>

#include "backend/DirectConversationSidebarPolicy.h"
#include "backend/Backend.h"
#include "backend/NetworkRequest.h"
#include "backend/Storage.h"
#include "backend/QByteArrayCreator.h"
#include "backend/types/BackendChannel.h"

namespace Mattermost {

namespace {

QJsonObject preference(const QString& userId,
                       const QString& category,
                       const QString& name,
                       const QString& value)
{
    return QJsonObject {
        {QStringLiteral("user_id"), userId},
        {QStringLiteral("category"), category},
        {QStringLiteral("name"), name},
        {QStringLiteral("value"), value},
    };
}

} // namespace

void ConversationsManager::admitStoredConversation(BackendChannel& channel, bool refreshExisting)
{
    if (&channel.storage != &storage_
        || (channel.type != BackendChannel::directChannel
            && channel.type != BackendChannel::groupChannel))
        return;

    // The authoritative category cache belongs to the account, not the
    // currently visible tree. Preserve placement and manual ordering.
    // Reconcile every loaded team containing this global conversation.
    QStringList changedTeams;
    for (auto team = categoriesByTeam.begin(); team != categoriesByTeam.end(); ++team) {
        bool present = false;
        bool refresh = false;
        for (const auto& category : team->categories) {
            if (category.channelIds.contains(channel.id)) {
                present = true;
                // A direct category is limited by recency even with manual
                // display order. Other categories only need recent sorting.
                refresh |= category.type == QLatin1String("direct_messages")
                    || category.sorting == QLatin1String("recent");
            }
        }
        if (present) {
            if (refreshExisting && refresh) changedTeams.append(team.key());
            continue;
        }
        auto* direct = team->categoryByType(QStringLiteral("direct_messages"));
        if (direct && promoteSidebarConversation(direct->channelIds, channel.id))
            changedTeams.append(team.key());
    }
    for (const auto& teamId : changedTeams)
        emit categoriesChanged(teamId);
}

bool ConversationsManager::canHideDirectConversation(const BackendChannel& channel) const
{
    const auto userId = currentUserId();
    if (&channel.storage != &storage_ || storage_.getChannelById(channel.id) != &channel
        || userId.isEmpty() || channel.delete_at || channel.id.isEmpty())
        return false;
    return channel.type == BackendChannel::groupChannel
        || (channel.type == BackendChannel::directChannel
            && !channel.name.isEmpty() && channel.name != userId);
}

void ConversationsManager::hideDirectConversation(BackendChannel& channel,
                                                   std::function<void(bool)> callback)
{
    if (!backend || !httpConnector || !canHideDirectConversation(channel)
        || pendingDirectHides.contains(channel.id)) {
        if (callback) callback(false);
        return;
    }
    const auto id = channel.id;
    const bool direct = channel.type == BackendChannel::directChannel;
    // Storage normalizes a direct channel's name to its peer user ID.
    const auto key = direct ? channel.name : id;
    const auto pending = std::make_shared<bool>(false);
    pendingDirectHides.insert(id, pending);
    const QPointer<QObject> context(sessionConnections);
    QJsonArray payload{preference(currentUserId(),
        direct ? QStringLiteral("direct_channel_show") : QStringLiteral("group_channel_show"),
        key, QStringLiteral("false"))};
    NetworkRequest request(backend->networkSession(), QStringLiteral("users/")
        + currentUserId() + QStringLiteral("/preferences"));
    httpConnector->put(request, QByteArrayCreator(payload), HttpResponseCallback(
        [this, context, pending, id, key, direct, callback = std::move(callback)]
        (const QJsonDocument&, const QNetworkReply& reply) {
        if (!context || pendingDirectHides.value(id) != pending)
            return;
        pendingDirectHides.remove(id);
        const int status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply.error() == QNetworkReply::NoError && status >= 200 && status < 300;
        if (ok) {
            (direct ? directChannelVisibility : groupChannelVisibility).insert(key, false);
            // An older in-flight preference snapshot must not undo the confirmed write.
            if (preferencesLoading) {
                ++preferenceRequestGeneration;
                preferencesLoading = false;
                preferencesLoaded = false;
            }
        }
        // Activity after admission of the hide wins even if its HTTP reply is late.
        auto* live = storage_.getChannelById(id);
        if (*pending && live && (live->type == BackendChannel::directChannel
                                  || live->type == BackendChannel::groupChannel))
            resurfaceDirectConversation(*live, live->last_post_at);
        else if (ok && !preferencesLoaded)
            retrieveChannelPreferences();
        if (ok)
            emit channelActivityReset();
        if (callback) callback(ok);
    }));
}

void ConversationsManager::resurfaceDirectConversation(BackendChannel& channel, uint64_t activityAt)
{
    if (channel.type != BackendChannel::directChannel
        && channel.type != BackendChannel::groupChannel) {
        return;
    }

    // A confirmed post is newer channel activity even when the separately
    // fetched channel object still carries an older last_post_at snapshot.
    channel.last_post_at = std::max(channel.last_post_at, activityAt);
    if (const auto pending = pendingDirectHides.value(channel.id)) {
        *pending = true;
        admitStoredConversation(channel, true);
        return;
    }

    const QString userId = currentUserId();
    if (userId.isEmpty()) {
        return;
    }

    QJsonArray preferences;
    if (channel.type == BackendChannel::directChannel) {
        // Storage already normalized the remote pair name to the peer ID.
        const QString peerUserId = channel.name;
        if (peerUserId.isEmpty() || peerUserId == userId)
            return;

        const bool visible = directChannelVisibility.value(peerUserId, false);
        directChannelVisibility.insert(peerUserId, true);

        if (!visible) {
            const uint64_t now = static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch());
            activityTracker.setOpenTime(channel.id, now);
            preferences.push_back(preference(
                userId, QStringLiteral("direct_channel_show"), peerUserId,
                QStringLiteral("true")));
            preferences.push_back(preference(
                userId, QStringLiteral("channel_open_time"), channel.id,
                QString::number(now)));
        }
    } else {
        const bool visible = groupChannelVisibility.value(channel.id, false);
        groupChannelVisibility.insert(channel.id, true);
        if (!visible) {
            preferences.push_back(preference(
                userId, QStringLiteral("group_channel_show"), channel.id,
                QStringLiteral("true")));
        }
    }

    // Update existing recent categories too: a membership change is not
    // required for a conversation to move to the top or enter the visible limit.
    admitStoredConversation(channel, true);

    if (preferences.isEmpty() || !backend || !httpConnector) {
        return;
    }

    NetworkRequest request(backend->networkSession(), QStringLiteral("users/") + userId + QStringLiteral("/preferences"));
    const QPointer<QObject> context(sessionConnections);
    httpConnector->put(request, QByteArrayCreator(preferences),
                      HttpResponseCallback([this, context](const QJsonDocument&, const QNetworkReply&) {
        if (context && !preferencesLoaded)
            retrieveChannelPreferences();
    }));
}

} // namespace Mattermost
