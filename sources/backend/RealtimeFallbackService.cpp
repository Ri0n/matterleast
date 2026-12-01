#include "RealtimeFallbackService.h"

#include <QHash>
#include <QPointer>
#include <QSet>

#include "Backend.h"
#include "PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "log.h"

namespace Mattermost {
namespace {

constexpr int PollIntervalMs = 5000;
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
    if (watches.isEmpty())
        stopPolling();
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
    pollTimer.setInterval(PollIntervalMs);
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
    if (polling || watches.isEmpty() || !backend.loggedIn()
        || backend.webSocketConnectionState() == WebSocketConnector::ConnectionState::Connected) {
        return;
    }

    polling = true;
    LOG_DEBUG("WebSocket unavailable; enabling active-channel HTTP polling");
    pollTimer.start();
    pollNow();
}

void RealtimeFallbackService::stopPolling()
{
    if (!polling) {
        return;
    }

    polling = false;
    pollTimer.stop();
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
