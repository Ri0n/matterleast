#include "IndexedPostSource.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendPost.h"

#include <algorithm>

#include "backend/types/BackendChannel.h"

namespace Mattermost {

// Keep a bounded contiguous suffix as normal scrolling fills adjacent pages.
// Never infer chronology from the channel's unordered resident body cache.
void IndexedPostSource::trackCachedTail(PostRepository& repository, const QString& rootId,
                                        ChannelHistoryMode mode)
{
    const int limit = !rootId.isEmpty() ? ThreadCacheWindowSize
        : mode == ChannelHistoryMode::Inline ? InlineCacheWindowSize : ClassicCacheWindowSize;
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(this, &AbstractPostSource::rangeAvailable, timer, [this, timer, limit](int, int last) {
        if (last >= itemCount() - limit && !timer->isActive()) timer->start(150);
    });
    connect(timer, &QTimer::timeout, this, [this, &repository, rootId, limit, mode] {
        if (!channelGuard || !recoveryRequested()) return;
        const int last = itemCount() - 1;
        if (last < 0 || !isAvailable(last)) return;
        const auto* newest = postAt(last);
        if (!newest || (rootId.isEmpty() && newest->create_at != channelHistoryEdge(channel, mode))) return;
        QStringList ids;
        for (int i = last; i >= 0 && ids.size() < limit; --i) {
            const auto id = postIdAt(i);
            if (id.isEmpty() || id == rootId || !isPostPositionAuthoritative(id)) break;
            ids.prepend(id);
        }
        repository.storeConfirmedTail(channel.id, rootId, ids, mode);
    });
}

IndexedPostSource::IndexedPostSource(BackendChannel& channelInstance, QObject* parent)
    : AbstractPostSource(parent)
    , channelGuard(&channelInstance)
    , channel(channelInstance)
{
    connect(&channel, &BackendChannel::onPostBodyAvailabilityChanged,
            this, [this](const QString& postId, bool available) {
        const int index = indexOfPost(postId);
        if (index >= 0) {
            // Concrete sources may impose stronger row-availability rules than
            // raw body residency. In particular, ThreadPostSource keeps a newly
            // estimated navigation target non-materializable until a server
            // window confirms its logical position.
            emit bodyAvailabilityChanged(index, index,
                                         available && isAvailable(index));
        }
    });
}

void IndexedPostSource::bindTypingContext(const QString& rootId)
{
    typingRootId_ = rootId;
    typingClock_.start();
    typingTimer_.setSingleShot(true);
    connect(&typingTimer_, &QTimer::timeout, this, [this] {
        if (typingActivity_.expire(typingClock_.elapsed()))
            emit typingChanged();
        scheduleTypingExpiration();
    });
    connect(&channel, &BackendChannel::typingObserved, this,
            [this](const QString& root, const QString& user, int lifetimeMs) {
        if (!typingRequested_ || !channelGuard || root != typingRootId_ || channel.id.isEmpty())
            return;
        const bool added = typingActivity_.observe(user, typingClock_.elapsed(), lifetimeMs);
        scheduleTypingExpiration();
        if (added)
            emit typingChanged();
    });
    connect(&channel, &BackendChannel::typingProfileResolved, this,
            [this](const QString& userId) {
        // A delayed profile must not revive an expired/finished notification
        // or notify a thread in which the user has not been typing.
        if (channelGuard && typingRequested_ && typingActivity_.contains(userId))
            emit typingChanged();
    });
    connect(&channel, &BackendChannel::typingEnded, this,
            [this](const QString& root, const QString& user) {
        if (!channelGuard || root != typingRootId_)
            return;
        if (typingActivity_.remove(user)) {
            scheduleTypingExpiration();
            emit typingChanged();
        }
    });
}

void IndexedPostSource::setTypingRequested(bool requested)
{
    typingRequested_ = requested;
    if (!requested)
        clearTyping();
}

void IndexedPostSource::clearTyping()
{
    typingTimer_.stop();
    if (typingActivity_.clear())
        emit typingChanged();
}

QStringList IndexedPostSource::typingUsers() const
{
    return channelGuard && typingRequested_
        ? typingActivity_.users() : QStringList();
}

void IndexedPostSource::scheduleTypingExpiration()
{
    const qint64 next = typingActivity_.nextExpiryMs();
    if (next == std::numeric_limits<qint64>::max()) {
        typingTimer_.stop();
        return;
    }
    const qint64 remaining = std::max<qint64>(1, next - typingClock_.elapsed());
    typingTimer_.start(static_cast<int>(std::min<qint64>(remaining, 600000)));
}

QVector<int> IndexedPostSource::availableIndices() const
{
    QVector<int> result;
    for (int i : postIndexes)
        if (isAvailable(i)) result.append(i);
    std::sort(result.begin(), result.end());
    return result;
}

bool IndexedPostSource::isAvailable(int index) const
{
    return channelGuard
        && index >= 0 && index < static_cast<int>(postIds.size())
        && !postIds.at(index).isEmpty()
        && channelGuard->postIdToPost.contains(postIds.at(index));
}

BackendPost* IndexedPostSource::postAt(int index) const
{
    if (!isAvailable(index)) {
        return nullptr;
    }
    return channelGuard
        ? channelGuard->postIdToPost.value(postIds.at(index), nullptr)
        : nullptr;
}

QString IndexedPostSource::postIdAt(int index) const
{
    return index >= 0 && index < static_cast<int>(postIds.size())
        ? postIds.at(index) : QString();
}

int IndexedPostSource::indexOfPost(const QString& postId) const
{
    return postIndexes.value(postId, -1);
}

IndexedPostSource::ExactWindowMutation IndexedPostSource::assignExactWindow(
    int first,
    const QStringList& ids)
{
    ExactWindowMutation mutation;
    if (postIds.isEmpty() || ids.isEmpty()) {
        return mutation;
    }

    first = std::max(0, std::min(first, static_cast<int>(postIds.size()) - 1));
    const int count = std::min(static_cast<int>(ids.size()),
                               static_cast<int>(postIds.size()) - first);
    if (count <= 0) {
        return mutation;
    }

    mutation.first = first;
    mutation.last = first + count - 1;

    // First remove old occurrences of identities that are moving into this
    // exact window. Doing this as a separate pass also makes swaps safe.
    for (int offset = 0; offset < count; ++offset) {
        const QString& id = ids.at(offset);
        if (id.isEmpty()) {
            continue;
        }
        const int target = first + offset;
        const int existing = postIndexes.value(id, -1);
        if (existing >= 0 && existing != target && !postIds.at(existing).isEmpty()) {
            postIndexes.remove(id);
            postIds[existing].clear();
            mutation.concreteChanged.insert(existing);
            mutation.mappingChanged = true;
        }
    }

    for (int offset = 0; offset < count; ++offset) {
        const QString& id = ids.at(offset);
        if (id.isEmpty()) {
            continue;
        }
        const int target = first + offset;
        if (postIds.at(target) == id) {
            continue;
        }
        if (!postIds.at(target).isEmpty()) {
            postIndexes.remove(postIds.at(target));
            mutation.concreteChanged.insert(target);
        }
        postIds[target] = id;
        postIndexes.insert(id, target);
        mutation.mappingChanged = true;
    }

    return mutation;
}

void IndexedPostSource::publishExactWindow(const ExactWindowMutation& mutation)
{
    if (!mutation.isValid() || !mutation.mappingChanged) {
        return;
    }

    for (int index : mutation.concreteChanged) {
        mappingChanged(index, index);
    }
    emit rangeAvailable(mutation.first, mutation.last);
}

bool IndexedPostSource::resizeLogicalTail(int count)
{
    count = std::max(0, count);
    if (count == static_cast<int>(postIds.size())) {
        return false;
    }

    for (int i = count; i < postIds.size(); ++i) {
        if (!postIds.at(i).isEmpty()) postIndexes.remove(postIds.at(i));
    }
    postIds.resize(count);
    emit itemCountChanged(count);
    return true;
}

void IndexedPostSource::insertEmptyLogicalSlots(int first, int count)
{
    first = std::max(0, std::min(first, static_cast<int>(postIds.size())));
    count = std::max(0, count);
    if (count == 0) {
        return;
    }

    postIds.insert(first, count, QString());
    rebuildIndex();
    emit itemsInserted(first, count);
}

void IndexedPostSource::eraseLogicalSlots(int first, int count)
{
    first = std::max(0, std::min(first, static_cast<int>(postIds.size())));
    count = std::max(0, std::min(count, static_cast<int>(postIds.size()) - first));
    if (count == 0) {
        return;
    }

    for (int i = 0; i < count; ++i) {
        postIds.removeAt(first);
    }
    rebuildIndex();
    emit itemsRemoved(first, count);
}

void IndexedPostSource::rebuildIndex()
{
    postIndexes.clear();
    const int count = static_cast<int>(postIds.size());
    for (int index = 0; index < count; ++index) {
        if (!postIds.at(index).isEmpty()) {
            postIndexes.insert(postIds.at(index), index);
        }
    }
}

} // namespace Mattermost
