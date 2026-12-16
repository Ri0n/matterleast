#pragma once

namespace Mattermost {

// Desktop notification eligibility for NEW ROOT posts. Muted channels,
// own posts, already-active conversations and thread replies are filtered
// separately by AccountNotifications and are intentionally unaffected by this setting.
enum class ChannelRootNotificationMode {
    MentionsOnly = 0,
    MentionsOrFavorites = 1,
    AllUnmuted = 2,
};

inline ChannelRootNotificationMode channelRootNotificationModeFromSetting(int value)
{
    switch (value) {
    case 0: return ChannelRootNotificationMode::MentionsOnly;
    case 2: return ChannelRootNotificationMode::AllUnmuted;
    default: return ChannelRootNotificationMode::MentionsOrFavorites;
    }
}

// Replies in Following are explicitly subscribed to, independently of
// channel-root Favorites preferences. Mentions remain universally eligible.
inline bool shouldNotifyThreadReply(bool mentioned, bool followed, bool notifyFollowed = true)
{
    return mentioned || (followed && notifyFollowed);
}

inline bool shouldNotifyRootPost(bool directConversation, bool mentioned, bool favorite,
                                 bool notifyMentions, bool notifyFavorites, bool notifyAll)
{
    return directConversation || (mentioned && notifyMentions) || (favorite && notifyFavorites) || notifyAll;
}

inline bool shouldSuppressVisibleNotification(bool focused, bool visible)
{
    return focused && visible;
}

inline bool shouldNotifyRootPost(bool directConversation,
                                 bool mentioned,
                                 bool favorite,
                                 ChannelRootNotificationMode mode)
{
    // Direct messages and group messages do not participate in the setting.
    if (directConversation || mentioned) return true;

    switch (mode) {
    case ChannelRootNotificationMode::MentionsOnly:
        return false;
    case ChannelRootNotificationMode::MentionsOrFavorites:
        return favorite;
    case ChannelRootNotificationMode::AllUnmuted:
        return true;
    }
    return favorite;
}

} // namespace Mattermost
