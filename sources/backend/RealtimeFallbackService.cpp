#include "RealtimeFallbackService.h"

#include <algorithm>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPointer>
#include <QSet>

#include "Backend.h"
#include "NetworkRequest.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include "PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "log.h"

namespace Mattermost {
namespace {

constexpr int PollPageSize = 100;

}

void RealtimeFallbackService::watch(QObject& consumer, BackendChannel& channel)
{
    if (watches.value(&consumer).channel == &channel)
        return;
    unwatch(&consumer);
    Watch watch;
    watch.channel = &channel;
    watch.destroyed = connect(&consumer, &QObject::destroyed, this,
                              [this, key = &consumer] { unwatch(key); });
    watches.insert(&consumer, watch);
    if (backend.webSocketConnectionState() != WebSocketConnector::ConnectionState::Connected)
        startPolling();
}

void RealtimeFallbackService::unwatch(QObject* consumer)
{
    const auto watch = watches.take(consumer);
    disconnect(watch.destroyed);
    if (watches.isEmpty()) {
        polling = false;
        pollTimer.stop();
    }
}

bool RealtimeFallbackService::hasDemand(const QString& channelId) const
{
    for (const auto& watch : watches) {
        if (watch.channel && watch.channel->id == channelId)
            return true;
    }
    return false;
}

RealtimeFallbackService::RealtimeFallbackService(Backend& sourceBackend)
    : QObject(&sourceBackend)
    , backend(sourceBackend)
{
    const auto configure = [this](QTimer& timer, const char* key, int defaultSeconds) {
        auto* option = MLOptions::instance()->optionObject<int>(QString::fromLatin1(key), defaultSeconds);
        const auto apply = [target = &timer](const QVariant& value) {
            target->setInterval(std::max(1, std::min(86400, value.toInt())) * 1000);
        };
        apply(option->value());
        connect(option, &MLOptionObject::changed, this, apply);
    };
    configure(pollTimer, REALTIME_FALLBACK_POST_SECONDS, REALTIME_FALLBACK_POST_SECONDS_DEFAULT);
    configure(activityTimer, REALTIME_FALLBACK_ACTIVITY_SECONDS, REALTIME_FALLBACK_ACTIVITY_SECONDS_DEFAULT);
    connect(&activityTimer, &QTimer::timeout, this, &RealtimeFallbackService::pollActivity);
    connect(&backend, &Backend::onAllTeamChannelsPopulated, this, [this] { startPolling(); });
    connect(&pollTimer, &QTimer::timeout, this, &RealtimeFallbackService::pollNow);
    connect(&backend, &Backend::onWebSocketConnectionStateChanged, this,
            [this](WebSocketConnector::ConnectionState state) {
        // Connected means authenticated event delivery, not just a TCP socket.
        // Keep subscriptions intact so a later outage resumes automatically.
        if (state == WebSocketConnector::ConnectionState::Connected
            || state == WebSocketConnector::ConnectionState::Disconnected)
            stopPolling();
        else
            startPolling();
    });
    connect(&backend, &Backend::sessionEnding,
            this, &RealtimeFallbackService::endSession);
}

void RealtimeFallbackService::startPolling()
{
    if (!backend.loggedIn()
        || backend.webSocketConnectionState() == WebSocketConnector::ConnectionState::Connected)
        return;
    if (activityPollingAllowed() && !activityTimer.isActive())
        activityTimer.start();
    if (polling || watches.isEmpty())
        return;

    polling = true;
    LOG_DEBUG("WebSocket unavailable; enabling active-channel HTTP polling");
    pollTimer.start();
    pollNow();
}

void RealtimeFallbackService::stopPolling()
{
    const bool wasPolling = polling || activityTimer.isActive();
    polling = false;
    pollTimer.stop();
    activityTimer.stop();
    ++activityGeneration;
    activityInFlight = false;
    if (!wasPolling)
        return;
    LOG_DEBUG("WebSocket restored; disabling active-channel HTTP polling");
}

void RealtimeFallbackService::endSession()
{
    stopPolling();
    for (const auto& watch : watches)
        disconnect(watch.destroyed);
    watches.clear();
    requestsInFlight.clear();
}

bool RealtimeFallbackService::activityPollingAllowed() const
{
    return backend.loggedIn() && backend.accountCatalogReady()
        && backend.webSocketConnectionState() != WebSocketConnector::ConnectionState::Connected;
}

void RealtimeFallbackService::pollActivity()
{
    if (!activityPollingAllowed() || activityInFlight)
        return;
    activityInFlight = true;
    const auto generation = ++activityGeneration;
    const QPointer<RealtimeFallbackService> guard(this);
    NetworkRequest request(backend.networkSession(), QStringLiteral("users/me/channels"));
    request.setPriority(QNetworkRequest::LowPriority);
    backend.httpTransport().get(request, HttpResponseCallback(
        [guard, generation](const QJsonDocument& doc, const QNetworkReply& reply) {
        if (!guard || generation != guard->activityGeneration)
            return;
        if (!guard->activityPollingAllowed() || reply.error() != QNetworkReply::NoError || !doc.isArray()) {
            guard->activityInFlight = false;
            return;
        }
        const auto channels = doc.array();
        guard->backend.fetchChannelMemberships(
            [guard, generation, channels](bool success, const QJsonArray& memberships) {
            if (!guard || generation != guard->activityGeneration)
                return;
            guard->activityInFlight = false;
            if (!success || !guard->activityPollingAllowed())
                return;
            // Only update counters for known channels without a current history
            // consumer. Never fetch their posts or change catalog membership.
            QSet<QString> updated;
            auto& storage = guard->backend.getStorage();
            for (const auto& value : channels) {
                const auto json = value.toObject();
                const QString id = json.value(QStringLiteral("id")).toString();
                auto* channel = storage.getChannelById(id);
                if (!channel || guard->hasDemand(id)
                    || !json.contains(QStringLiteral("total_msg_count")))
                    continue;
                const auto lastPostAt = json.value(QStringLiteral("last_post_at")).toVariant().toULongLong();
                // A poll of a channel that was active earlier may race a newer
                // local observation. Keep the newer counters in that case.
                if (lastPostAt < channel->last_post_at)
                    continue;
                channel->last_post_at = lastPostAt;
                channel->total_msg_count = std::max(channel->total_msg_count,
                    json.value(QStringLiteral("total_msg_count")).toInt());
                if (json.contains(QStringLiteral("last_root_post_at")))
                    channel->last_root_post_at = std::max<uint64_t>(channel->last_root_post_at,
                        json.value(QStringLiteral("last_root_post_at")).toVariant().toULongLong());
                if (json.contains(QStringLiteral("total_msg_count_root"))) {
                    const int roots = json.value(QStringLiteral("total_msg_count_root")).toInt();
                    channel->total_msg_count_root = channel->has_total_msg_count_root
                        ? std::max(channel->total_msg_count_root, roots) : roots;
                    channel->has_total_msg_count_root = true;
                }
                updated.insert(id);
            }
            QJsonArray filtered;
            for (const auto& value : memberships) {
                const auto id = value.toObject().value(QStringLiteral("channel_id")).toString();
                if (updated.contains(id))
                    filtered.append(value);
            }
            if (!filtered.isEmpty())
                emit guard->backend.serverChannelActivitySnapshot(filtered);
        });
    }));
}

void RealtimeFallbackService::pollNow()
{
    if (!polling || !backend.loggedIn()
        || backend.webSocketConnectionState() == WebSocketConnector::ConnectionState::Connected)
        return;
    // A channel and its detached threads may have several subscribers. Poll
    // each channel once, without coupling the transport to frontend identity.
    QHash<QString, QPointer<BackendChannel>> channels;
    for (const auto& watch : watches) {
        if (watch.channel)
            channels.insert(watch.channel->id, watch.channel);
    }
    for (const auto& channel : channels) {
        if (channel && !requestsInFlight.contains(channel->id))
            pollChannel(*channel);
    }
}

void RealtimeFallbackService::pollChannel(BackendChannel& source)
{
    auto* channel = &source;
    QSet<QString> knownPostIds;
    for (auto it = channel->postIdToPost.cbegin(); it != channel->postIdToPost.cend(); ++it) {
        knownPostIds.insert(it.key());
    }

    BackendPost* newestRootPost = nullptr;
    for (BackendPost& post : channel->posts) {
        if (post.hidden || !post.root_id.isEmpty()) {
            continue;
        }
        if (!newestRootPost
            || post.create_at > newestRootPost->create_at
            || (post.create_at == newestRootPost->create_at && post.id > newestRootPost->id)) {
            newestRootPost = &post;
        }
    }

    const QString channelId = channel->id;
    requestsInFlight.insert(channelId);
    QPointer<RealtimeFallbackService> guard(this);
    QPointer<BackendChannel> channelGuard(channel);
    auto deliver = [guard, channelGuard, channelId, knownPostIds](const PostRepository::Page& page) {
        if (!guard) {
            return;
        }
        guard->requestsInFlight.remove(channelId);
        if (!page.success || !channelGuard || !guard->backend.loggedIn()
            || !guard->polling || !guard->hasDemand(channelId)
            || guard->backend.webSocketConnectionState() == WebSocketConnector::ConnectionState::Connected) {
            return;
        }

        for (const QString& postId : page.postIds) {
            if (knownPostIds.contains(postId)) {
                continue;
            }
            BackendPost* post = channelGuard->postIdToPost.value(postId, nullptr);
            if (!post) {
                continue;
            }

            // PostRepository has already merged and cached the snapshot. Publish
            // only identities that were absent when this poll started, so every
            // polling cycle delivers a newly discovered post at most once.
            emit channelGuard->onNewPost(*post);
            emit guard->backend.onNewPost(*channelGuard, *post);
        }
    };

    auto& repository = PostRepository::instance(backend);
    if (newestRootPost) {
        repository.loadChannelAfter(*channel, newestRootPost->id,
                                    PollPageSize, std::move(deliver));
    } else {
        repository.loadChannelPage(*channel, 0, PollPageSize, std::move(deliver));
    }
}

} // namespace Mattermost
