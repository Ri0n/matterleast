/**
 * @file ChannelUnreadPostSelection.h
 * @brief Select a safe unread navigation target from a Mattermost PostList.
 */
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace Mattermost {

/**
 * A legacy /posts/unread response may contain replies even if the channel
 * uses CRT root counters. Request collapsedThreads on the server in that case,
 * and still validate the response: opening a reply via openPost() would
 * incorrectly navigate into a thread instead of the unread parent.
 *
 * For root-only navigation accept only a post whose root_id is explicitly
 * empty in the same server response. If the short unread window contains no
 * verified root, return no target: the caller can open the channel's latest
 * root timeline instead of jumping to an unrelated thread reply.
 */
inline QString selectChannelUnreadPostId(const QJsonObject& response,
                                         bool rootsOnly,
                                         const QHash<QString, quint64>& readRoots = {},
                                         const QString& ownUserId = {})
{
    const QJsonArray order = response.value(QStringLiteral("order")).toArray();
    const QJsonObject posts = response.value(QStringLiteral("posts")).toObject();
    for (int i = order.size() - 1; i >= 0; --i) {
        const QString postId = order.at(i).toString();
        if (postId.isEmpty() || (rootsOnly && readRoots.contains(postId))) {
            continue;
        }
        if (!rootsOnly) {
            return postId;
        }
        const QJsonValue value = posts.value(postId);
        if (!value.isObject()) {
            continue; // Missing metadata is not proof of a root post.
        }
        const QJsonObject post = value.toObject();
        if (!ownUserId.isEmpty() && post.value(QStringLiteral("user_id")).toString() == ownUserId)
            continue;
        if (post.contains(QStringLiteral("root_id"))
            && post.value(QStringLiteral("root_id")).isString()
            && post.value(QStringLiteral("root_id")).toString().isEmpty()) {
            return postId;
        }
    }
    return {};
}

/** A cached FirstUnread cursor must obey the same parent/root boundary. */
inline bool isConversationTargetCompatible(bool rootsOnly,
                                           bool postMetadataKnown,
                                           const QString& rootId)
{
    return !rootsOnly || (postMetadataKnown && rootId.isEmpty());
}

} // namespace Mattermost
