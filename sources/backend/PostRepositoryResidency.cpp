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

struct EvictionCandidate {
    QPointer<BackendChannel> channel;
    QString postId;
    qint64 touchedAt = 0;
    qint64 accountedBytes = 0;
};

} // namespace

PostResidencyLease::PostResidencyLease(PostRepository* repositoryInstance,
                                       QString channelIdInstance,
                                       QString postIdInstance)
    : repository(repositoryInstance)
    , channelId(std::move(channelIdInstance))
    , postId(std::move(postIdInstance))
{
}

PostResidencyLease::~PostResidencyLease()
{
    reset();
}

PostResidencyLease::PostResidencyLease(PostResidencyLease&& other) noexcept
    : repository(other.repository)
    , channelId(std::move(other.channelId))
    , postId(std::move(other.postId))
{
    other.repository.clear();
    other.channelId.clear();
    other.postId.clear();
}

PostResidencyLease& PostResidencyLease::operator=(PostResidencyLease&& other) noexcept
{
    if (this == &other) {
        return *this;
    }
    reset();
    repository = other.repository;
    channelId = std::move(other.channelId);
    postId = std::move(other.postId);
    other.repository.clear();
    other.channelId.clear();
    other.postId.clear();
    return *this;
}

void PostResidencyLease::reset()
{
    if (repository) {
        repository->releasePostLease(channelId, postId);
    }
    repository.clear();
    channelId.clear();
    postId.clear();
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
    if (forceAdmission && !channel->postIdToPost.contains(postId)) {
        return;
    }

    const qint64 bytes = accountedJsonBytes(postObject);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (it == residentBodies.end()) {
        ResidentBodyState state;
        state.accountedBytes = bytes;
        state.touchedAt = now;
        state.serverObservation = serverObservation;
        residentBodies.insert(key, state);
        residentAccountedBytes += bytes;
    } else {
        residentAccountedBytes += bytes - it->accountedBytes;
        it->accountedBytes = bytes;
        it->touchedAt = now;
        it->serverObservation = std::max(it->serverObservation, serverObservation);
    }

    if (residentAccountedBytes > configuredHardBytes()) {
        scheduleResidentSweep();
    }
}

PostResidencyLease PostRepository::leasePost(const BackendPost& post)
{
    if (post.channel_id.isEmpty() || post.id.isEmpty()) {
        return {};
    }

    BackendChannel* channel = storage.getChannelById(post.channel_id);
    if (!channel || channel->postIdToPost.value(post.id, nullptr) != &post) {
        // Pinned-post dialogs and transient notification objects can also create
        // PostWidgets. They own different BackendPost instances and must not pin
        // a same-ID resident channel body accidentally.
        return {};
    }

    const QString key = residencyKey(post.channel_id, post.id);
    auto state = residentBodies.find(key);
    if (state == residentBodies.end()) {
        ResidentBodyState fallback;
        fallback.accountedBytes = fallbackAccountedBytes(post);
        fallback.touchedAt = QDateTime::currentMSecsSinceEpoch();
        residentBodies.insert(key, fallback);
        residentAccountedBytes += fallback.accountedBytes;
    } else {
        state->touchedAt = QDateTime::currentMSecsSinceEpoch();
    }

    residentLeaseCounts[key] = residentLeaseCounts.value(key, 0) + 1;
    if (!post.isDeleted)
        queuePostValidation(key);
    if (residentAccountedBytes > configuredHardBytes()) {
        scheduleResidentSweep();
    }
    return PostResidencyLease(this, post.channel_id, post.id);
}

void PostRepository::validateLeasedPosts()
{
    postRecoveryFence = nextObservationSequence();
    ++postValidationGeneration;
    postValidationQueue.clear();
    postValidationPending.clear();
    postValidationInFlight = 0;
    for (const auto& key : residentLeaseCounts.keys())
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
        QPointer<PostRepository> guard(this);
        coalescedGet(QStringLiteral("posts/") + postId + QStringLiteral("?include_deleted=false"),
            [guard, generation, key, channelId, postId](QVariant status, const QJsonDocument& doc,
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
                if (channel && channel->postIdToPost.contains(postId)
                    && request.observationSequence >= guard->postRecoveryFence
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
    return residentLeaseCounts.value(residencyKey(channelId, postId), 0) > 0;
}

void PostRepository::releasePostLease(const QString& channelId,
                                      const QString& postId)
{
    if (shuttingDown) return;
    const QString key = residencyKey(channelId, postId);
    auto it = residentLeaseCounts.find(key);
    if (it == residentLeaseCounts.end()) {
        return;
    }
    --(*it);
    if (*it <= 0) {
        residentLeaseCounts.erase(it);
        auto state = residentBodies.find(key);
        if (state != residentBodies.end()) {
            // Idle TTL starts when the last active consumer lets go, not when a
            // long-lived widget/edit session first acquired its lease. Pressure
            // eviction remains independent of TTL.
            state->touchedAt = QDateTime::currentMSecsSinceEpoch();
        }
    }
    if (residentAccountedBytes > configuredHardBytes()) {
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

        for (const BackendPost& post : channel->posts) {
            const QString key = residencyKey(channel->id, post.id);
            currentKeys.insert(key);
            auto state = residentBodies.find(key);
            if (state == residentBodies.end()) {
                ResidentBodyState fallback;
                fallback.accountedBytes = fallbackAccountedBytes(post);
                // Unknown legacy residents get a full TTL grace period instead
                // of being treated as ancient merely because accounting started.
                fallback.touchedAt = now;
                state = residentBodies.insert(key, fallback);
            }
            currentBytes += state->accountedBytes;

            if (residentLeaseCounts.value(key, 0) > 0
                || !channel->canEvictPostBody(post.id)) {
                continue;
            }
            candidates.push_back(EvictionCandidate {
                channel,
                post.id,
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
    for (auto it = residentLeaseCounts.begin(); it != residentLeaseCounts.end();) {
        if (!currentKeys.contains(it.key())) {
            it = residentLeaseCounts.erase(it);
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
        if (!candidate.channel
            || isPostLeased(candidate.channel->id, candidate.postId)
            || !candidate.channel->canEvictPostBody(candidate.postId)
            || !candidate.channel->evictPostBody(candidate.postId)) {
            return false;
        }
        const QString key = residencyKey(candidate.channel->id, candidate.postId);
        auto state = residentBodies.find(key);
        const qint64 bytes = state == residentBodies.end()
            ? candidate.accountedBytes : state->accountedBytes;
        currentBytes = std::max<qint64>(0, currentBytes - bytes);
        residentBodies.remove(key);
        residentLeaseCounts.remove(key);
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
