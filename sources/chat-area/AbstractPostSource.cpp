#include "AbstractPostSource.h"

#include <algorithm>

#include "backend/types/BackendPost.h"

namespace Mattermost {

quint64 AbstractPostSource::unreadCountAfter(quint64 serverCount,
                                            const QString& observedPostId) const
{
    if (!serverCount || observedPostId.isEmpty())
        return serverCount;
    const int index = indexOfPost(observedPostId);
    if (index >= 0 && isAuthoritativeRow(index)) {
        const int remaining = std::max(0, authoritativeItemCount() - index - 1);
        return std::min(serverCount, static_cast<quint64>(remaining));
    }
    return serverCount;
}

int AbstractPostSource::firstUnreadIndex(quint64 unreadCount, const QString& observedPostId,
                                         const QString& firstUnreadPostId) const
{
    const int count = authoritativeItemCount();
    if (!unreadCount || count <= 0)
        return -1;
    if (!observedPostId.isEmpty()) {
        const int index = indexOfPost(observedPostId);
        if (index >= 0 && index + 1 < count && isAuthoritativeRow(index + 1))
            return index + 1;
    }
    if (!firstUnreadPostId.isEmpty()) {
        const int index = indexOfPost(firstUnreadPostId);
        if (index >= 0 && isAuthoritativeRow(index))
            return index;
    }
    return count - static_cast<int>(std::min(static_cast<quint64>(count), unreadCount));
}

bool AbstractPostSource::isAfter(const BackendPost& lhs, const BackendPost& rhs)
{
    return lhs.create_at != rhs.create_at ? lhs.create_at > rhs.create_at : lhs.id > rhs.id;
}

BackendPost* AbstractPostSource::newestAuthoritativePost(const QVector<int>& indices,
    const std::function<bool(int)>& eligible, int& index) const
{
    index = -1;
    BackendPost* newest = nullptr;
    for (int row : indices) {
        if (!isAuthoritativeRow(row) || !eligible(row))
            continue;
        auto* post = postAt(row);
        if (post && !post->id.isEmpty() && (!newest || isAfter(*post, *newest))) {
            index = row;
            newest = post;
        }
    }
    return newest;
}

const BackendPost* AbstractPostSource::previousAvailablePost(int index) const
{
    if (index <= 0 || index >= itemCount() || !isAvailable(index)
        || !isAvailable(index - 1))
        return nullptr;
    return postAt(index - 1);
}

} // namespace Mattermost
