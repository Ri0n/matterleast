#pragma once

#include "Settings.h"
#include <QVariant>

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

enum class NotificationDelivery { Off = 0, PopupOnly = 1, PopupAndSound = 2 };

struct MessageNotificationDelivery {
    NotificationDelivery direct;
    NotificationDelivery channelMentions;
    NotificationDelivery threadMentions;
    NotificationDelivery favorites;
    NotificationDelivery allChannels;
    NotificationDelivery followed;
    NotificationDelivery threadTabs;
};

inline NotificationDelivery deliveryFromLegacy(bool enabled)
{
    return enabled ? NotificationDelivery::PopupAndSound : NotificationDelivery::Off;
}

inline NotificationDelivery deliveryFromSetting(int value, NotificationDelivery fallback)
{
    switch (value) {
    case 0: return NotificationDelivery::Off;
    case 1: return NotificationDelivery::PopupOnly;
    case 2: return NotificationDelivery::PopupAndSound;
    default: return fallback;
    }
}

// The old channel mode predates the independent booleans. Read both
// generations without writing settings just by opening the dialog.
template<class Read>
MessageNotificationDelivery legacyNotificationDelivery(const Read& read)
{
    const auto mode = channelRootNotificationModeFromSetting(read(
        CHANNEL_ROOT_NOTIFICATION_MODE, QVariant(CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT)).toInt());
    return {
        NotificationDelivery::PopupAndSound,
        deliveryFromLegacy(read(NOTIFY_CHANNEL_MENTIONS, QVariant(true)).toBool()),
        NotificationDelivery::PopupAndSound,
        deliveryFromLegacy(read(NOTIFY_CHANNEL_FAVORITES,
            QVariant(mode != ChannelRootNotificationMode::MentionsOnly)).toBool()),
        deliveryFromLegacy(read(NOTIFY_ALL_CHANNELS,
            QVariant(mode == ChannelRootNotificationMode::AllUnmuted)).toBool()),
        deliveryFromLegacy(read(NOTIFY_FOLLOWED_THREADS, QVariant(true)).toBool()),
        NotificationDelivery::Off
    };
}

// Existing inclusion preferences carry over, but desktop sound defaults
// distinguish followed threads from standalone navigation tabs.
template<class Read>
MessageNotificationDelivery desktopNotificationDeliveryDefaults(const Read& read)
{
    auto defaults = legacyNotificationDelivery(read);
    if (defaults.followed != NotificationDelivery::Off)
        defaults.followed = NotificationDelivery::PopupOnly;
    defaults.threadTabs = NotificationDelivery::PopupAndSound;
    return defaults;
}

template<class Read>
MessageNotificationDelivery messageNotificationDelivery(const Read& read)
{
    const auto defaults = desktopNotificationDeliveryDefaults(read);
    const auto get = [&](const char* key, NotificationDelivery fallback) {
        bool ok = false;
        const int value = read(key, QVariant(int(fallback))).toInt(&ok);
        return ok ? deliveryFromSetting(value, fallback) : fallback;
    };
    return {
        get(NOTIFY_DELIVERY_DIRECT, defaults.direct),
        get(NOTIFY_DELIVERY_CHANNEL_MENTIONS, defaults.channelMentions),
        get(NOTIFY_DELIVERY_THREAD_MENTIONS, defaults.threadMentions),
        get(NOTIFY_DELIVERY_FAVORITES, defaults.favorites),
        get(NOTIFY_DELIVERY_ALL, defaults.allChannels),
        get(NOTIFY_DELIVERY_FOLLOWED, defaults.followed),
        get(NOTIFY_DELIVERY_THREAD_TABS, defaults.threadTabs)
    };
}

// Inclusion rules are additive, but the most specific enabled rule selects
// sound delivery. In particular PopupOnly overrides a broader audible rule.
inline NotificationDelivery rootPostDelivery(bool directConversation, bool mentioned, bool favorite,
                                             const MessageNotificationDelivery& settings)
{
    if (directConversation) return settings.direct;
    if (mentioned && settings.channelMentions != NotificationDelivery::Off) return settings.channelMentions;
    if (favorite && settings.favorites != NotificationDelivery::Off) return settings.favorites;
    return settings.allChannels;
}

inline NotificationDelivery threadReplyDelivery(bool mentioned, bool openThreadTab, bool followed,
                                                 const MessageNotificationDelivery& settings)
{
    if (mentioned && settings.threadMentions != NotificationDelivery::Off) return settings.threadMentions;
    if (openThreadTab && settings.threadTabs != NotificationDelivery::Off) return settings.threadTabs;
    if (followed) return settings.followed;
    return NotificationDelivery::Off;
}

inline bool shouldSuppressVisibleNotification(bool focused, bool visible)
{
    return focused && visible;
}

} // namespace Mattermost
