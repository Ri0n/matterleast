/**
 * @file Settings.h
 * @brief Settings keys definition
 * @author Lyubomir Filipov
 * @date Dec 8, 2022
 *
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

static constexpr const char* DOWNLOAD_LOCATION = "config/downloadLocation";
static constexpr const char* DOWNLOAD_ASK = "config/downloadAsk";
static constexpr bool DOWNLOAD_ASK_DEFAULT = false;
static constexpr const char* DOWNLOAD_MAX_MB = "config/managedDownloadMaxMB";
static constexpr int DOWNLOAD_MAX_MB_DEFAULT = 5120;
static constexpr const char* DOWNLOAD_IMAGE_PREVIEWS = "config/imagePreviews";
static constexpr bool DOWNLOAD_IMAGE_PREVIEWS_DEFAULT = true;
static constexpr const char* DOWNLOAD_EXTERNAL_IMAGES = "config/directExternalImagePreviews";
static constexpr bool DOWNLOAD_EXTERNAL_IMAGES_DEFAULT = true;
static constexpr const char* DOWNLOAD_IMAGE_MAX_WIDTH = "config/imageMaxWidth";
static constexpr int DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT = 600;
static constexpr const char* DOWNLOAD_IMAGE_MAX_HEIGHT = "config/imageMaxHeight";
static constexpr int DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT = 400;

static constexpr const char* COMPOSER_SEND_WITH_CTRL_ENTER =
    "composer/sendWithCtrlEnter";
static constexpr bool COMPOSER_SEND_WITH_CTRL_ENTER_DEFAULT = false;
static constexpr const char* COMPOSER_MINIMUM_HEIGHT = "composer/minimumHeight";
static constexpr int COMPOSER_MINIMUM_HEIGHT_DEFAULT = 0;
static constexpr int COMPOSER_MAXIMUM_HEIGHT = 300;

// Default to Mattermost's native permalink preview forwarding. The alternate
// mode sends a standalone Markdown copy with source attribution in post props.
static constexpr const char* FORWARD_WITH_PERMALINK = "chat/forwardWithPermalink";
static constexpr bool FORWARD_WITH_PERMALINK_DEFAULT = true;
static constexpr const char* COMPOSER_FORMATTING_TOOLBAR_VISIBLE =
    "composer/formattingToolbarVisible";
static constexpr bool COMPOSER_FORMATTING_TOOLBAR_VISIBLE_DEFAULT = true;
static constexpr const char* COMPOSER_FORMATTING_TOOLBAR_PINNED =
    "composer/formattingToolbarPinned";
static constexpr bool COMPOSER_FORMATTING_TOOLBAR_PINNED_DEFAULT = true;
static constexpr const char* SPELLCHECK_ENABLED = "composer/spellCheckEnabled";
static constexpr bool SPELLCHECK_ENABLED_DEFAULT = true;
static constexpr const char* SPELLCHECK_LANGUAGES = "composer/spellLanguages";
static constexpr const char* SPELLCHECK_CUSTOM_WORDS = "composer/spellCustomWords";

// Desktop notifications for new root posts in public/private channels.
// 0: mentions only; 1: mentions or favorites; 2: all unmuted channels.
// Direct/group conversations and thread reply rules are independent.
static constexpr const char* CHANNEL_ROOT_NOTIFICATION_MODE =
    "notifications/channelRootMode";
static constexpr int CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT = 1;
static constexpr const char* NOTIFY_CHANNEL_MENTIONS = "notifications/channelMentions";
static constexpr const char* NOTIFY_CHANNEL_FAVORITES = "notifications/channelFavorites";
static constexpr const char* NOTIFY_ALL_CHANNELS = "notifications/allChannels";
static constexpr const char* NOTIFY_FOLLOWED_THREADS = "notifications/followedThreads";

// Desktop message delivery: 0 = off, 1 = popup only, 2 = popup and sound.
// Legacy boolean keys above remain the migration defaults and mobile controls.
static constexpr const char* NOTIFY_DELIVERY_DIRECT = "notifications/delivery/direct";
static constexpr const char* NOTIFY_DELIVERY_CHANNEL_MENTIONS = "notifications/delivery/channelMentions";
static constexpr const char* NOTIFY_DELIVERY_THREAD_MENTIONS = "notifications/delivery/threadMentions";
static constexpr const char* NOTIFY_DELIVERY_FAVORITES = "notifications/delivery/favorites";
static constexpr const char* NOTIFY_DELIVERY_ALL = "notifications/delivery/allChannels";
static constexpr const char* NOTIFY_DELIVERY_FOLLOWED = "notifications/delivery/followedThreads";
// Keep the original setting key for existing development builds of this option.
static constexpr const char* NOTIFY_DELIVERY_THREAD_TABS = "notifications/delivery/pinnedThreads";
static constexpr const char* ACTIVITY_COMPACT = "sidebar/activityCompact";
static constexpr bool ACTIVITY_COMPACT_DEFAULT = false;
static constexpr const char* CHANNEL_TREE_MODE = "sidebar/threadTrees";
static constexpr const char* CHANNEL_TREE_DAYS = "sidebar/threadHistoryDays";
static constexpr const char* SIDEBAR_COMPACT = "sidebar/compact";
static constexpr const char* SHOW_UNREAD_IN_COLLAPSED = "sidebar/showUnreadInCollapsed";
static constexpr const char* EMOJI_ANIMATION_MODE = "appearance/emojiAnimationMode";
static constexpr int EMOJI_ANIMATION_MODE_DEFAULT = 1;

// Thread headers may show elapsed time or the same local clock time as channels.
// Existing installations keep the current relative-time presentation.
static constexpr const char* THREAD_RELATIVE_TIMESTAMPS =
    "chat/threadRelativeTimestamps";
static constexpr bool THREAD_RELATIVE_TIMESTAMPS_DEFAULT = true;
static constexpr const char* SHOW_LAST_REPLY_TIME = "chat/showLastReplyTime";
static constexpr const char* SHOW_THREAD_FOLLOW_ICON = "chat/showThreadFollowIcon";

static constexpr const char* INTERFACE_LANGUAGE = "appearance/interfaceLanguage";
static constexpr const char* INTERFACE_LANGUAGE_DEFAULT = "system";

static constexpr const char* APPEARANCE_SCHEME = "appearance/colorScheme";
static constexpr const char* APPEARANCE_SCHEME_DEFAULT = "default";
static constexpr const char* APPEARANCE_CUSTOM_SCHEMES = "appearance/customSchemes";
static constexpr const char* APPEARANCE_DESKTOP_MODE = "appearance/desktopMode";
static constexpr const char* APPEARANCE_CORNER_RADIUS = "appearance/cornerRadius";
static constexpr int CORNER_RADIUS_DEFAULT = 5;
static constexpr int CORNER_RADIUS_MAX = 16;
static constexpr const char* APPEARANCE_WINDOW_OFFSET = "appearance/windowOffset";
static constexpr int WINDOW_OFFSET_DEFAULT = 5;
static constexpr int WINDOW_OFFSET_MAX = 16;
static constexpr const char* APPEARANCE_ROUNDED_CORNERS = "appearance/roundedCorners";
static constexpr const char* APPEARANCE_SYSTEM_LIGHT_SCHEME = "appearance/systemLightScheme";
static constexpr const char* APPEARANCE_SYSTEM_DARK_SCHEME = "appearance/systemDarkScheme";
static constexpr const char* CHAT_AVATAR_SIZE = "appearance/chatAvatarSize";
static constexpr const char* TOP_RIGHT_TOOLBAR = "appearance/topRightToolbar";
static constexpr const char* PROFILE_AVATAR_SIZE = "appearance/profileAvatarSize";
static constexpr const char* CHAT_STACK_REACTIONS = "appearance/stackReactions";
static constexpr const char* CHAT_SMOOTH_SCROLL = "appearance/smoothScroll";
static constexpr const char* CHAT_MODERN_WALLPAPER_MODE = "appearance/modernWallpaperMode";
static constexpr const char* CHAT_MODERN_WALLPAPER_FILE = "appearance/modernWallpaperFile";
static constexpr const char* CHAT_THEME = "appearance/chatTheme";
static constexpr const char* CHAT_THEME_DEFAULT = "modern";
static constexpr const char* CHAT_BUBBLE_COLUMNS = "appearance/bubbleColumns";
static constexpr int CHAT_BUBBLE_COLUMNS_DEFAULT = 80;
static constexpr int CHAT_BUBBLE_COLUMNS_MIN = 20;
static constexpr int CHAT_BUBBLE_COLUMNS_MAX = 160;
static constexpr const char* CHAT_BUBBLE_WALLPAPER_MODE = "appearance/bubbleWallpaperMode";
static constexpr const char* CHAT_BUBBLE_WALLPAPER_MODE_DEFAULT = "pattern";
static constexpr const char* CHAT_BUBBLE_WALLPAPER_FILE = "appearance/bubbleWallpaperFile";
static constexpr const char* CHAT_BUBBLE_ALLOW_TRAILING = "appearance/bubbleAllowTrailing";
static constexpr bool CHAT_BUBBLE_ALLOW_TRAILING_DEFAULT = true;
static constexpr const char* CHAT_FONT = "font.chat";
static constexpr const char* INTERFACE_FONT = "font.interface";
// Family only. Empty uses the platform's installed system fixed font;
// code point size continues to track the configured chat font.
static constexpr const char* CODE_FONT_FAMILY = "chat/codeFontFamily";

static constexpr const char* EMOJI_DEFAULT_SKIN_TONE =
    "emoji/defaultSkinTone";
static constexpr int EMOJI_DEFAULT_SKIN_TONE_DEFAULT = 0;
static constexpr const char* EMOJI_DEFAULT_GENDER = "emoji/defaultGender";
static constexpr int EMOJI_DEFAULT_GENDER_DEFAULT = 0;
static constexpr const char* EMOJI_RENDER_CLASSIC = "emoji/renderClassicSmileys";
static constexpr bool EMOJI_RENDER_CLASSIC_DEFAULT = true;
static constexpr const char* EMOJI_CONVERT_CLASSIC = "emoji/convertClassicSmileys";
static constexpr bool EMOJI_CONVERT_CLASSIC_DEFAULT = true;

// AI is excluded at compile time by default, and separately opt-in at runtime.
// Model selection and authentication belong to the selected ACP agent.
static constexpr const char* AI_AGENT_ENABLED = "ai/agent/enabled";
static constexpr bool AI_AGENT_ENABLED_DEFAULT = false;
static constexpr const char* AI_AGENT_COMMAND = "ai/agent/command";
static constexpr const char* AI_AGENT_ARGUMENTS = "ai/agent/arguments";

// Optional contextual right-hand thread pane. Channels, DMs and GMs share
// the same canonical parent conversation policy.
static constexpr const char* THREAD_SIDEBAR_FOLLOWS_CHANNEL =
    "navigation/threadSidebarFollowsChannel";
static constexpr bool THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT = true;
static constexpr const char* THREAD_SIDEBAR_RESIZE_WINDOW =
    "navigation/threadSidebarResizeWindow";
static constexpr bool THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT = true;
static constexpr const char* THREAD_AUTO_UNFOLLOW_DAYS = "navigation/autoUnfollowDays";
static constexpr int THREAD_AUTO_UNFOLLOW_MAX_DAYS = 3650;
static constexpr const char* OPEN_UNREAD_CONVERSATION_THREAD =
    "navigation/openUnreadConversationThread";
static constexpr bool OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT = true;

// Text filtering can temporarily suspend the Channels unread gate so a
// known read channel can still be found by name.
static constexpr const char* UNREAD_MODE_IGNORE_WHILE_FILTERING =
    "sidebar/unreadMode/ignoreWhileFiltering";
static constexpr bool UNREAD_MODE_IGNORE_WHILE_FILTERING_DEFAULT = true;

// -1 derives the legacy boundary. Otherwise bit i draws a line after group i.
inline constexpr auto ACTIVITY_CATEGORY_ORDER = "sidebar/activity/categoryOrder";
inline constexpr auto ACTIVITY_DIVIDERS = "sidebar/activity/dividers";
struct ActivitySetting {
    const char* enabled;
    const char* priority;
    bool enabledDefault;
    int priorityDefault;
};

inline constexpr ActivitySetting ActivitySettings[] = {
    {"sidebar/activity/unreadDirectEnabled", "sidebar/activity/unreadDirectPriority", true, 4},
    {"sidebar/activity/unreadGroupEnabled", "sidebar/activity/unreadGroupPriority", true, 4},
    {"sidebar/activity/unreadThreadsEnabled", "sidebar/activity/unreadThreadsPriority", true, 4},
    {"sidebar/activity/channelMentionsEnabled", "sidebar/activity/channelMentionsPriority", true, 4},
    {"sidebar/activity/manualEnabled", "sidebar/activity/manualPriority", true, 4},
    {"sidebar/activity/mutedChannelMentionsEnabled", "sidebar/activity/mutedChannelMentionsPriority", true, 3},
    {"sidebar/activity/channelsEnabled", "sidebar/activity/channelsPriority", true, 2},
    {"sidebar/activity/directEnabled", "sidebar/activity/directPriority", false, 1},
    {"sidebar/activity/groupEnabled", "sidebar/activity/groupPriority", false, 1},
    {"sidebar/activity/threadsEnabled", "sidebar/activity/threadsPriority", false, 1},
    {"sidebar/activity/mentionsEnabled", "sidebar/activity/mentionsPriority", false, 1},
    {"sidebar/activity/urgentEnabled", "sidebar/activity/urgentPriority", false, 1},
    {"sidebar/activity/personalEnabled", "sidebar/activity/personalPriority", true, 4},
};

// Unread tab source filters. Keep Following's historical queue visible by
// default, add unread channels, and exclude muted channels unless requested.
static constexpr const char* UNREAD_VIEW_FOLLOWING =
    "sidebar/unreadView/following";
static constexpr bool UNREAD_VIEW_FOLLOWING_DEFAULT = true;
static constexpr const char* UNREAD_VIEW_FAVORITES = "sidebar/unreadView/favorites";
static constexpr const char* UNREAD_VIEW_DIRECT = "sidebar/unreadView/direct";
static constexpr const char* UNREAD_VIEW_CHANNELS =
    "sidebar/unreadView/channels";
static constexpr bool UNREAD_VIEW_CHANNELS_DEFAULT = true;
static constexpr const char* UNREAD_VIEW_MUTED =
    "sidebar/unreadView/muted";
static constexpr bool UNREAD_VIEW_MUTED_DEFAULT = false;

// Historical attachment-file cache setting. Keep the key stable for existing
// installations, but expose it explicitly on the Cache settings tab.
static constexpr const char* CACHE_SIZE_MB = "config/cacheSizeMB";
static constexpr int CACHE_SIZE_MB_DEFAULT = 1000;

// HTTP fallback intervals (seconds), used only without verified WebSocket delivery.
static constexpr const char* REALTIME_FALLBACK_POST_SECONDS = "network/fallback/postSeconds";
static constexpr int REALTIME_FALLBACK_POST_SECONDS_DEFAULT = 5;
static constexpr const char* REALTIME_FALLBACK_ACTIVITY_SECONDS = "network/fallback/activitySeconds";
static constexpr int REALTIME_FALLBACK_ACTIVITY_SECONDS_DEFAULT = 300;

// Persistent post cache policy.
static constexpr const char* POST_CACHE_DISK_CHANNEL_IDLE_HOURS =
    "cache/posts/disk/channelIdleHours";
static constexpr int POST_CACHE_DISK_CHANNEL_IDLE_HOURS_DEFAULT = 10;

static constexpr const char* POST_CACHE_DISK_MAX_MB = "cache/posts/disk/maxMB";
static constexpr int POST_CACHE_DISK_MAX_MB_DEFAULT = 5 * 1024;

static constexpr const char* POST_CACHE_DISK_MAX_POSTS = "cache/posts/disk/maxPosts";
static constexpr int POST_CACHE_DISK_MAX_POSTS_DEFAULT = 10000;

static constexpr const char* POST_CACHE_DISK_MAX_THREAD_REPLIES =
    "cache/posts/disk/maxThreadReplies";
static constexpr int POST_CACHE_DISK_MAX_THREAD_REPLIES_DEFAULT = 1000;

static constexpr const char* POST_CACHE_DISK_MAINTENANCE_MINUTES =
    "cache/posts/disk/maintenanceMinutes";
static constexpr int POST_CACHE_DISK_MAINTENANCE_MINUTES_DEFAULT = 10;

// Resident post cache policy. The channel horizon is an admission/retention
// gate; it is intentionally independent from message activity so busy channels
// the user does not read cannot keep themselves hot forever.
static constexpr const char* POST_CACHE_MEMORY_CHANNEL_IDLE_MINUTES =
    "cache/posts/memory/channelIdleMinutes";
static constexpr int POST_CACHE_MEMORY_CHANNEL_IDLE_MINUTES_DEFAULT = 60;

static constexpr const char* POST_CACHE_MEMORY_HARD_MB = "cache/posts/memory/hardMB";
static constexpr int POST_CACHE_MEMORY_HARD_MB_DEFAULT = 160;

static constexpr const char* POST_CACHE_MEMORY_TARGET_MB = "cache/posts/memory/targetMB";
static constexpr int POST_CACHE_MEMORY_TARGET_MB_DEFAULT = 128;

static constexpr const char* POST_CACHE_MEMORY_POST_TTL_MINUTES =
    "cache/posts/memory/postTtlMinutes";
static constexpr int POST_CACHE_MEMORY_POST_TTL_MINUTES_DEFAULT = 5;

static constexpr const char* POST_CACHE_MEMORY_SWEEP_SECONDS =
    "cache/posts/memory/sweepSeconds";
static constexpr int POST_CACHE_MEMORY_SWEEP_SECONDS_DEFAULT = 30;
