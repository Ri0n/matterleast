#include "PostRepository.h"

#include <algorithm>
#include <limits>
#include <utility>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QSet>

#include "Backend.h"
#include "PostResidencyLease.h"
#include "Settings.h"
#include "options/MLOptions.h"
#include "Storage.h"
#include "types/BackendChannel.h"
#include "types/BackendPost.h"

namespace Mattermost {
namespace {

Q_LOGGING_CATEGORY(lcResidentPosts, "mattermost.cache.resident", QtWarningMsg)

constexpr qint64 MiB = 1024LL * 1024;
constexpr qint64 MinimumAccountedPostBytes = 4096;

QString residencyKey(const QString& channelId, const QString& postId)
{
    return channelId + QChar(0x1f) + postId;
}

qint64 configuredHardBytes()
{
    const qint64 mb = std::max<qint64>(
        1,
        MLOptions::instance()
            ->optionObject<int>(
                POST_CACHE_MEMORY_HARD_MB, POST_CACHE_MEMORY_HARD_MB_DEFAULT)
            ->value().toLongLong());
    return mb * MiB;
}

qint64 configuredTargetBytes()
{
    const qint64 hard = configuredHardBytes();
    const qint64 mb = std::max<qint64>(
        1,
        MLOptions::instance()
            ->optionObject<int>(
                POST_CACHE_MEMORY_TARGET_MB, POST_CACHE_MEMORY_TARGET_MB_DEFAULT)
            ->value().toLongLong());
    return std::min(hard, mb * MiB);
}

qint64 configuredTtlMs()
{
    const qint64 minutes = std::max<qint64>(
        1,
        MLOptions::instance()
            ->optionObject<int>(
                POST_CACHE_MEMORY_POST_TTL_MINUTES,
                POST_CACHE_MEMORY_POST_TTL_MINUTES_DEFAULT)
            ->value().toLongLong());
    return minutes * 60LL * 1000;
}

int configuredSweepMs()
{
    const qint64 seconds = std::max<qint64>(
        1,
        MLOptions::instance()
            ->optionObject<int>(
                POST_CACHE_MEMORY_SWEEP_SECONDS,
                POST_CACHE_MEMORY_SWEEP_SECONDS_DEFAULT)
            ->value().toLongLong());
    return static_cast<int>(std::min<qint64>(seconds * 1000,
                                             std::numeric_limits<int>::max()));
}

qint64 accountedJsonBytes(const QJsonObject& postObject)
{
    const qint64 wireBytes = QJsonDocument(postObject)
        .toJson(QJsonDocument::Compact).size();
    // The retained C++ object expands UTF-8 JSON into QStrings, containers,
    // attachments/reactions and allocator nodes. This is deliberately a stable
    // cache-accounting metric rather than a claim about process RSS.
    return std::max(MinimumAccountedPostBytes, 1024LL + wireBytes * 3);
}

qint64 fallbackAccountedBytes(const BackendPost& post)
{
    qint64 bytes = MinimumAccountedPostBytes;
    const auto addString = [&bytes](const QString& value) {
        bytes += static_cast<qint64>(value.capacity()) * sizeof(QChar) + 32;
    };

    addString(post.id);
    addString(post.user_id);
    addString(post.sender_name);
    addString(post.channel_id);
    addString(post.root_id);
    addString(post.parent_id);
    addString(post.original_id);
    addString(post.message);
    addString(post.type);
    addString(post.hashtags);
    addString(post.pending_post_id);
    for (const QString& participant : post.threadParticipantUserIds) {
        addString(participant);
    }
    for (const BackendFile& file : post.files) {
        bytes += sizeof(BackendFile) + 64;
        addString(file.id);
        addString(file.name);
        addString(file.mimeType);
        addString(file.extension);
    }
    for (const auto& reaction : post.reactions) {
        bytes += 64;
        for (const QString& user : reaction.second) {
            addString(user);
        }
    }
    if (post.props.isObject()) {
        bytes += QJsonDocument(post.props.toObject()).toJson(QJsonDocument::Compact).size() * 2LL;
    } else if (post.props.isArray()) {
        bytes += QJsonDocument(post.props.toArray()).toJson(QJsonDocument::Compact).size() * 2LL;
    }
    if (post.poll) {
        bytes += 2048;
    }
    return std::max(MinimumAccountedPostBytes, bytes);
}

// Compare the shared allocation, including an expired but nonempty weak owner.
bool sameBody(const std::weak_ptr<const BackendPost>& lhs,
              const std::weak_ptr<const BackendPost>& rhs)
{
    return !lhs.owner_before(rhs) && !rhs.owner_before(lhs);
}

bool hasBodyOwner(const std::weak_ptr<const BackendPost>& body)
{
    return !sameBody(body, {});
}

struct EvictionCandidate {
    QPointer<BackendChannel> channel;
    QString postId;
    std::weak_ptr<const BackendPost> body;
    qint64 touchedAt = 0;
    qint64 accountedBytes = 0;
};

} // namespace

PostResidencyLease::PostResidencyLease(PostRepository* owner,
                                       std::shared_ptr<const BackendPost> retained)
    : repository(owner)
    , body(std::move(retained))
{
}

PostResidencyLease::~PostResidencyLease()
{
    reset();
}

PostResidencyLease::PostResidencyLease(PostResidencyLease&& other) noexcept
    : repository(other.repository)
    , body(std::move(other.body))
{
    other.repository.clear();
}

PostResidencyLease& PostResidencyLease::operator=(PostResidencyLease&& other) noexcept
{
    if (this != &other) {
        reset();
        repository = other.repository;
        body = std::move(other.body);
        other.repository.clear();
    }
    return *this;
}

void PostResidencyLease::reset()
{
    if (repository && body)
        repository->releasePostLease(body);
    repository.clear();
    body.reset();
}

void PostRepository::initializeResidentMemory()
{
    residentSweepTimer.setSingleShot(false);
    residentSweepTimer.setInterval(configuredSweepMs());
    connect(&residentSweepTimer, &QTimer::timeout,
            this, &PostRepository::sweepResidentBodies);

    const auto watchForSweep = [this](const char* key, int defaultValue) {
        auto* option = MLOptions::instance()->optionObject<int>(key, defaultValue);
        connect(option, &MLOptionObject::changed, this,
                [this](const QVariant&) { scheduleResidentSweep(); });
    };
    watchForSweep(POST_CACHE_MEMORY_HARD_MB, POST_CACHE_MEMORY_HARD_MB_DEFAULT);
    watchForSweep(POST_CACHE_MEMORY_TARGET_MB, POST_CACHE_MEMORY_TARGET_MB_DEFAULT);
    watchForSweep(POST_CACHE_MEMORY_POST_TTL_MINUTES,
                  POST_CACHE_MEMORY_POST_TTL_MINUTES_DEFAULT);

    auto* sweepInterval = MLOptions::instance()->optionObject<int>(
        POST_CACHE_MEMORY_SWEEP_SECONDS,
        POST_CACHE_MEMORY_SWEEP_SECONDS_DEFAULT);
    connect(sweepInterval, &MLOptionObject::changed, this,
            [this](const QVariant& value) {
        const qint64 seconds = std::max<qint64>(1, value.toLongLong());
        residentSweepTimer.setInterval(static_cast<int>(
            std::min<qint64>(seconds * 1000, std::numeric_limits<int>::max())));
        scheduleResidentSweep();
    });

    residentSweepTimer.start();
}

void PostRepository::noteResidentSnapshot(const QJsonObject& postObject,
                                          bool forceAdmission, quint64 serverObservation)
{
    const QString postId = postObject.value(QStringLiteral("id")).toString();
    const QString channelId = postObject.value(QStringLiteral("channel_id")).toString();
    if (postId.isEmpty() || channelId.isEmpty()) {
        return;
    }

    BackendChannel* channel = storage.getChannelById(channelId);
    if (!channel) {
        return;
    }

    const QString key = residencyKey(channelId, postId);
    auto it = residentBodies.find(key);
    if (!forceAdmission && it == residentBodies.end()
        && !shouldRetainChannelInMemory(channelId)) {
        return;
    }
    const auto* current = channel->postIdToPost.value(postId, nullptr);
    if (forceAdmission && !current)
        return;
    const auto body = current ? current->weak_from_this() : std::weak_ptr<const BackendPost>{};
    if (it != residentBodies.end() && hasBodyOwner(it->body)
        && !sameBody(it->body, body)) {
        residentAccountedBytes -= it->accountedBytes;
        it = residentBodies.erase(it);
        // erase() returns the next hash iterator, not a missing-key marker.
        it = residentBodies.end();
    }

    const qint64 bytes = accountedJsonBytes(postObject);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (it == residentBodies.end()) {
        ResidentBodyState state;
        state.accountedBytes = bytes;
        state.touchedAt = now;
        state.serverObservation = serverObservation;
        state.body = body;
        residentBodies.insert(key, state);
        residentAccountedBytes += bytes;
    } else {
        residentAccountedBytes += bytes - it->accountedBytes;
        it->accountedBytes = bytes;
        it->touchedAt = now;
        it->serverObservation = std::max(it->serverObservation, serverObservation);
        it->body = body;
    }

    if (residentAccountedBytes > configuredHardBytes()) {
        scheduleResidentSweep();
    }
}

PostResidencyLease PostRepository::leasePost(const BackendPost& post)
{
    auto body = post.weak_from_this().lock();
    if (!body)
        return {}; // Stack-backed synchronous fixtures cannot be retained.

    BackendChannel* channel = storage.getChannelById(post.channel_id);
    if (!channel || channel->postIdToPost.value(post.id, nullptr) != &post)
        return PostResidencyLease(nullptr, std::move(body));

    const QString key = residencyKey(post.channel_id, post.id);
    auto state = residentBodies.find(key);
    if (state != residentBodies.end() && hasBodyOwner(state->body)
        && !sameBody(state->body, body)) {
        residentAccountedBytes -= state->accountedBytes;
        residentBodies.erase(state);
        state = residentBodies.end();
    }
    if (state == residentBodies.end()) {
        ResidentBodyState fallback;
        fallback.accountedBytes = fallbackAccountedBytes(post);
        fallback.touchedAt = QDateTime::currentMSecsSinceEpoch();
        fallback.body = body;
        residentBodies.insert(key, fallback);
        residentAccountedBytes += fallback.accountedBytes;
    } else {
        state->touchedAt = QDateTime::currentMSecsSinceEpoch();
        state->body = body;
    }

    activeBodies.insert(key, body);
    if (!post.isDeleted)
        queuePostValidation(key);
    if (residentAccountedBytes > configuredHardBytes()) {
        scheduleResidentSweep();
    }
    return PostResidencyLease(this, std::move(body));
}

void PostRepository::validateLeasedPosts()
{
    postRecoveryFence = nextObservationSequence();
    ++postValidationGeneration;
    postValidationQueue.clear();
    postValidationPending.clear();
    postValidationInFlight = 0;
    for (const auto& key : activeBodies.keys())
        queuePostValidation(key);
}

void PostRepository::queuePostValidation(const QString& key)
{
    if (!backend || !postRecoveryFence || postValidationPending.contains(key)
        || residentBodies.value(key).serverObservation >= postRecoveryFence)
        return;
    postValidationPending.insert(key);
    postValidationQueue.push_back(key);
    // A page merge may materialize a widget before its authoritative body has
    // been accounted. Defer dispatch so that such bodies need no extra GET.
    if (postValidationQueue.size() == 1)
        QTimer::singleShot(0, this, &PostRepository::pumpPostValidation);
}

void PostRepository::pumpPostValidation()
{
    // Active bodies are validated immediately; cold cached bodies join this
    // queue only when acquired by a consumer after the recovery fence.
    constexpr int MaxConcurrent = 4;
    while (backend && postValidationInFlight < MaxConcurrent && !postValidationQueue.isEmpty()) {
        const QString key = postValidationQueue.takeLast();
        const QString channelId = key.section(QChar(0x1f), 0, 0);
        const QString postId = key.section(QChar(0x1f), 1);
        auto* channel = storage.getChannelById(channelId);
        if (!channel || !isPostLeased(channelId, postId)
            || !channel->postIdToPost.contains(postId)
            || channel->postIdToPost.value(postId)->isDeleted
            || residentBodies.value(key).serverObservation >= postRecoveryFence) {
            postValidationPending.remove(key);
            continue;
        }

        ++postValidationInFlight;
        const auto generation = postValidationGeneration;
        const auto body = channel->postIdToPost.value(postId)->weak_from_this();
        QPointer<BackendChannel> requestedChannel(channel);
        QPointer<PostRepository> guard(this);
        coalescedGet(QStringLiteral("posts/") + postId + QStringLiteral("?include_deleted=false"),
            [guard, generation, key, channelId, postId, body, requestedChannel](QVariant status, const QJsonDocument& doc,
                                                 const RequestContext& request) {
                if (!guard || guard->postValidationGeneration != generation)
                    return;
                --guard->postValidationInFlight;
                guard->postValidationPending.remove(key);
                // A joined request may predate the current recovery fence.
                // It cannot validate a retained body, even if it succeeds.
                // The coalescer has already removed it, so a new GET can
                // now establish a fresh authoritative observation.
                if (request.observationSequence != 0
                    && request.observationSequence < guard->postRecoveryFence) {
                    guard->queuePostValidation(key);
                    guard->pumpPostValidation();
                    return;
                }
                auto* channel = guard->storage.getChannelById(channelId);
                const auto* current = channel ? channel->postIdToPost.value(postId, nullptr) : nullptr;
                if (!requestedChannel || channel != requestedChannel.data()
                    || !current || !sameBody(body, current->weak_from_this())) {
                    if (guard->isPostLeased(channelId, postId))
                        guard->queuePostValidation(key);
                    guard->pumpPostValidation();
                    return;
                }
                if (request.observationSequence >= guard->postRecoveryFence
                    && guard->residentObservations.value(postId).sequence <= request.observationSequence) {
                    const auto object = doc.object();
                    if (status.toInt() == QNetworkReply::NoError
                        && object.value(QStringLiteral("id")).toString() == postId
                        && object.value(QStringLiteral("channel_id")).toString() == channelId) {
                        const QJsonObject posts{{postId, object}};
                        guard->cachePosts(request.cacheAccount, posts, request.observationSequence);
                        guard->ingest(*channel, posts, request.observationSequence, true);
                    } else if (request.httpStatus == 404
                               && object.value(QStringLiteral("status_code")).toInt() == 404
                               && !object.value(QStringLiteral("id")).toString().isEmpty()) {
                        // A Mattermost not-found for a known post in a surviving
                        // channel is an unavailable body, unlike a transport
                        // failure or permission error. Keep the logical tombstone.
                        guard->noteResidentPostObservation(postId, request.observationSequence);
                        if (request.cacheAccount.isValid())
                            guard->postCache.removePost(request.cacheAccount.server, request.cacheAccount.userId,
                                                        postId, request.observationSequence);
                        if (!channel->postIdToPost.value(postId)->isDeleted)
                            channel->deletePost(postId);
                    }
                }
                if (guard) guard->pumpPostValidation();
            });
    }
}

bool PostRepository::isPostLeased(const QString& channelId,
                                  const QString& postId) const
{
    if (channelId.isEmpty() || postId.isEmpty()) {
        return false;
    }
    const auto* channel = storage.getChannelById(channelId);
    const auto* body = channel ? channel->postIdToPost.value(postId, nullptr) : nullptr;
    return body && body->weak_from_this().use_count() > 1;
}

void PostRepository::releasePostLease(const std::shared_ptr<const BackendPost>& body)
{
    if (shuttingDown || !body)
        return;
    const QString key = residencyKey(body->channel_id, body->id);
    const auto it = activeBodies.find(key);
    if (it == activeBodies.end()
        || !sameBody(it.value(), body))
        return; // A previous incarnation cannot release a replacement.

    const auto* channel = storage.getChannelById(body->channel_id);
    if (!channel || channel->postIdToPost.value(body->id, nullptr) != body.get()) {
        activeBodies.erase(it);
        return;
    }

    // One reference in the channel and this last consumer. Start the idle TTL
    // just before releasing the consumer's reference.
    if (body.use_count() == 2) {
        activeBodies.erase(it);
        auto state = residentBodies.find(key);
        if (state != residentBodies.end() && sameBody(state->body, body))
            state->touchedAt = QDateTime::currentMSecsSinceEpoch();
        if (residentAccountedBytes > configuredHardBytes())
            scheduleResidentSweep();
    }
}

void PostRepository::scheduleResidentSweep()
{
    if (residentSweepPending) {
        return;
    }
    residentSweepPending = true;
    QTimer::singleShot(0, this, [this] {
        residentSweepPending = false;
        sweepResidentBodies();
    });
}

void PostRepository::sweepResidentBodies()
{
    const int sweepMs = configuredSweepMs();
    if (residentSweepTimer.interval() != sweepMs) {
        residentSweepTimer.setInterval(sweepMs);
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 ttlMs = configuredTtlMs();
    const qint64 hardBytes = configuredHardBytes();
    const qint64 targetBytes = configuredTargetBytes();

    QVector<EvictionCandidate> candidates;
    QSet<QString> currentKeys;
    QSet<BackendChannel*> seenChannels;
    qint64 currentBytes = 0;

    for (auto channelIt = storage.channels.cbegin(); channelIt != storage.channels.cend(); ++channelIt) {
        BackendChannel* channel = channelIt.value();
        if (!channel || seenChannels.contains(channel)) {
            continue;
        }
        seenChannels.insert(channel);

        for (const auto& handle : channel->posts) {
            const BackendPost& post = *handle;
            const QString key = residencyKey(channel->id, post.id);
            currentKeys.insert(key);
            auto state = residentBodies.find(key);
            const auto body = post.weak_from_this();
            if (state != residentBodies.end() && hasBodyOwner(state->body)
                && !sameBody(state->body, body)) {
                residentBodies.erase(state);
                state = residentBodies.end();
            }
            if (state == residentBodies.end()) {
                ResidentBodyState fallback;
                fallback.accountedBytes = fallbackAccountedBytes(post);
                // Unknown legacy residents get a full TTL grace period instead
                // of being treated as ancient merely because accounting started.
                fallback.touchedAt = now;
                state = residentBodies.insert(key, fallback);
            }
            state->body = body;
            currentBytes += state->accountedBytes;

            if (!channel->canEvictPostBody(post.id)) {
                continue;
            }
            candidates.push_back(EvictionCandidate {
                channel,
                post.id,
                body,
                state->touchedAt,
                state->accountedBytes,
            });
        }
    }

    for (auto it = residentBodies.begin(); it != residentBodies.end();) {
        if (!currentKeys.contains(it.key())) {
            it = residentBodies.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = activeBodies.begin(); it != activeBodies.end();) {
        auto state = residentBodies.find(it.key());
        if (!currentKeys.contains(it.key()) || state == residentBodies.end()
            || !sameBody(it.value(), state->body)) {
            it = activeBodies.erase(it);
        } else if (it.value().use_count() <= 1) {
            // A non-lease owner may have dropped its handle. Never shorten
            // the idle grace period in that case.
            state->touchedAt = now;
            it = activeBodies.erase(it);
        } else {
            ++it;
        }
    }
    residentAccountedBytes = currentBytes;

    std::sort(candidates.begin(), candidates.end(), [](const EvictionCandidate& lhs,
                                                        const EvictionCandidate& rhs) {
        if (lhs.touchedAt != rhs.touchedAt) {
            return lhs.touchedAt < rhs.touchedAt;
        }
        return lhs.postId < rhs.postId;
    });

    const auto evict = [this, &currentBytes](const EvictionCandidate& candidate) {
        const auto* current = candidate.channel
            ? candidate.channel->postIdToPost.value(candidate.postId, nullptr) : nullptr;
        if (!current || !sameBody(candidate.body, current->weak_from_this())
            || !candidate.channel->canEvictPostBody(candidate.postId))
            return false;
        const QString key = residencyKey(candidate.channel->id, candidate.postId);
        if (!candidate.channel->evictPostBody(candidate.postId))
            return false;
        auto state = residentBodies.find(key);
        // The availability signal can synchronously admit a replacement.
        // Never erase bookkeeping belonging to that new allocation.
        if (state != residentBodies.end() && sameBody(state->body, candidate.body)) {
            currentBytes = std::max<qint64>(0, currentBytes - state->accountedBytes);
            residentBodies.erase(state);
        } else {
            currentBytes = std::max<qint64>(0, currentBytes - candidate.accountedBytes);
        }
        const auto active = activeBodies.find(key);
        if (active != activeBodies.end() && sameBody(active.value(), candidate.body))
            activeBodies.erase(active);
        return true;
    };

    // TTL is independent from pressure: an unleased body not touched for the
    // configured period is cold even when plenty of budget remains.
    for (const EvictionCandidate& candidate : std::as_const(candidates)) {
        if (now - candidate.touchedAt >= ttlMs) {
            evict(candidate);
        }
    }

    // The hard limit is an accounted cap. Once crossed, evict oldest unleased
    // bodies until the lower pressure target is reached, creating hysteresis.
    if (currentBytes > hardBytes) {
        for (const EvictionCandidate& candidate : std::as_const(candidates)) {
            if (currentBytes <= targetBytes) {
                break;
            }
            evict(candidate);
        }
    }

    residentAccountedBytes = currentBytes;
    if (residentAccountedBytes > hardBytes) {
        qCWarning(lcResidentPosts).nospace()
            << "resident post cache remains above hard limit: accounted="
            << residentAccountedBytes << " hard=" << hardBytes
            << " target=" << targetBytes
            << " (remaining bodies are leased or dependency-pinned)";
    }
}

} // namespace Mattermost
