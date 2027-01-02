// SPDX-License-Identifier: MIT
#include "options/ConversationAliases.h"
#include "navigation/ThreadNavigationOptions.h"
#include "backend/ChannelHistoryMode.h"
#include "ApplicationSettings.h"
#include "MLOptions.h"
#include "Settings.h"
#include "notifications/SoundTheme.h"
#include "notifications/RootNotificationPolicy.h"
#include "options/AppearanceCatalog.h"
#include "options/AppearanceScheme.h"
#include "options/DownloadLocation.h"

#include "backend/emoji/EmojiDefs.h"
#include <QCoreApplication>
#include <QStandardPaths>
#include <QStringList>

namespace Mattermost {

QVariantMap applicationSchemeChoices(const AppearanceCatalog& catalog, bool desktop)
{
    // Empty mapping is native in Auto and the matching built-in in forced modes.
    const auto native = QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Native")},
                                    {"value", QStringLiteral("")}};
    QVariantMap result;
    if (desktop) {
        QVariantList light{native}, dark{native};
        light += catalog.choices(0);
        dark += catalog.choices(1);
        result.insert(APPEARANCE_SYSTEM_LIGHT_SCHEME, light);
        result.insert(APPEARANCE_SYSTEM_DARK_SCHEME, dark);
    } else {
        QVariantList all{QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Default (dark)")},
            {"value", QStringLiteral("default")}}};
        all += catalog.choices();
        result.insert(APPEARANCE_SCHEME, all);
    }
    return result;
}

namespace {
QString tr(const char* text) { return QCoreApplication::translate("ApplicationSettings", text); }

QVariantList descriptors(const ApplicationSettingsFeatures& features)
{
    QVariantList result;
    QString page, pageTitle, group, tab, tabTitle;
    const auto section = [&](const char* id, const char* title, const char* heading,
                             const char* tabId = "", const char* tabLabel = "") {
        page = QString::fromLatin1(id);
        pageTitle = tr(title);
        group = tr(heading);
        tab = features.desktop ? QString::fromLatin1(tabId) : QString();
        tabTitle = tab.isEmpty() ? QString() : tr(tabLabel);
    };
    const auto add = [&](const char* key, const char* title, const char* type,
                         const QVariant& fallback, const QVariantMap& extras = {}) {
        QVariantMap field{{"key", QString::fromLatin1(key)}, {"title", tr(title)},
            {"type", QString::fromLatin1(type)}, {"default", fallback}, {"page", page},
            {"pageTitle", pageTitle}, {"group", group}};
        if (!tab.isEmpty()) {
            field.insert("tab", tab);
            field.insert("tabTitle", tabTitle);
        }
        for (auto it = extras.cbegin(); it != extras.cend(); ++it)
            field.insert(it.key(), it.value());
        result.append(field);
    };
    const auto integer = [&](const char* key, const char* title, int fallback,
                             int min, int max, const char* suffix = "",
                             const QVariantMap& extra = {}) {
        QVariantMap properties{{"minimum", min}, {"maximum", max}, {"suffix", tr(suffix)}};
        for (auto it = extra.cbegin(); it != extra.cend(); ++it)
            properties.insert(it.key(), it.value());
        add(key, title, "integer", fallback, properties);
    };

    section("appearance", QT_TRANSLATE_NOOP("ApplicationSettings", "Appearance"), "",
        "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
    add(INTERFACE_LANGUAGE, QT_TRANSLATE_NOOP("ApplicationSettings", "Language (after restart)"), "choice",
        QString::fromLatin1(INTERFACE_LANGUAGE_DEFAULT),
        {{"objectName", "interfaceLanguage"},
         {"description", QCoreApplication::translate("ApplicationSettings", "Restart MatterLeast to apply the interface language.")},
         {"choices", QVariantList{
             QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "System language")}, {"value", QStringLiteral("system")}},
             QVariantMap{{"title", QStringLiteral("English")}, {"value", QStringLiteral("en")}},
             QVariantMap{{"title", QStringLiteral("Русский")}, {"value", QStringLiteral("ru")}}}}});
    if (features.desktop) {
        section("appearance", QT_TRANSLATE_NOOP("ApplicationSettings", "Appearance"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Thread display"),
            "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
        const QVariantList modes{
            QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Classic"))}, {"value", 0}},
            QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Inline threads"))}, {"value", 1}},
            QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Latest response"))}, {"value", 2}}};
        add(ChannelModeKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Channel default"), "choice", 0, {{"choices", modes}});
        add(DirectModeKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Direct message default"), "choice", 0, {{"choices", modes}});
        add(GroupModeKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Group message default"), "choice", 0, {{"choices", modes}});
        integer(ReorderKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Reorder interval (0 = instant)"), 1000, 0, 60000, " ms");
    }
    add(THREAD_RELATIVE_TIMESTAMPS, QT_TRANSLATE_NOOP("ApplicationSettings", "Time in threads"), "choice", THREAD_RELATIVE_TIMESTAMPS_DEFAULT,
        {{"objectName", "threadTimestampFormat"}, {"choices", QVariantList{
            QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Relative (e.g. 5 minutes ago)")}, {"value", true}},
            QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Clock time (same as channels)")}, {"value", false}}}}});
    if (features.desktop) {
        add(SHOW_LAST_REPLY_TIME, QT_TRANSLATE_NOOP("ApplicationSettings", "Show last reply time next to reply count"),
            "boolean", false, {{"objectName", "showLastReplyTime"}});
        add(SHOW_THREAD_FOLLOW_ICON, QT_TRANSLATE_NOOP("ApplicationSettings", "Show a bell on followed threads"),
            "boolean", true, {{"objectName", "showThreadFollowIcon"}});
    }
    if (features.desktop) {
        section("appearance", QT_TRANSLATE_NOOP("ApplicationSettings", "Appearance"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Aliases"), "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
        add(Aliases::enabled.toLatin1().constData(), QT_TRANSLATE_NOOP("ApplicationSettings", "Enable aliases"),
            "boolean", true, {{"preview", true},
                {"actionTitle", QCoreApplication::translate("ApplicationSettings", "Clear all aliases")},
                {"groupDescription", QCoreApplication::translate("ApplicationSettings",
                    "Aliases are local names for channels and threads that only you see on this device. Set them in the settings for each channel or thread.")}});
        const auto aliasField = [&](const QString& key, const char* title, const char* description = nullptr) {
            QVariantMap options{{"preview", true}, {"enabledKey", Aliases::enabled}};
            if (description) options.insert("description", tr(description));
            add(key.toLatin1().constData(), title, "boolean", key != Aliases::header, options);
        };
        aliasField(Aliases::channels, QT_TRANSLATE_NOOP("ApplicationSettings", "Channel list"));
        aliasField(Aliases::activity, QT_TRANSLATE_NOOP("ApplicationSettings", "Activity"));
        aliasField(Aliases::header, QT_TRANSLATE_NOOP("ApplicationSettings", "Channel header"));
        aliasField(Aliases::thread, QT_TRANSLATE_NOOP("ApplicationSettings", "Thread header"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Show the thread alias alongside the parent chat. Use the chat’s alias if available."));
        aliasField(Aliases::tabs, QT_TRANSLATE_NOOP("ApplicationSettings", "Conversation tabs"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Show aliases on tabs. A thread with its own alias shows only that alias. Otherwise it uses the parent chat’s alias if available."));
        aliasField(Aliases::distinguish, QT_TRANSLATE_NOOP("ApplicationSettings", "Underline aliases"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "The dotted underline becomes solid on hover. Even without underlining, hover over an alias to see the original name or message."));
    }
    section("appearance", QT_TRANSLATE_NOOP("ApplicationSettings", "Appearance"), QT_TRANSLATE_NOOP("ApplicationSettings", "Emoji"),
        "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
    add(EMOJI_ANIMATION_MODE, QT_TRANSLATE_NOOP("ApplicationSettings", "Animate emoji"), "choice",
        EMOJI_ANIMATION_MODE_DEFAULT, {{"choices", QVariantList{
            QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "None"))}, {"value", 0}},
            QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Except custom status"))}, {"value", 1}},
            QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "All"))}, {"value", 2}}}}});
    add(EMOJI_RENDER_CLASSIC, QT_TRANSLATE_NOOP("ApplicationSettings", "Render text smileys as emoji in messages"),
        "boolean", EMOJI_RENDER_CLASSIC_DEFAULT, {{"objectName", "renderClassicSmileys"}});

    section("appearance", QT_TRANSLATE_NOOP("ApplicationSettings", "Appearance"), features.desktop ? "" : QT_TRANSLATE_NOOP("ApplicationSettings", "Fonts"),
        "fonts", QT_TRANSLATE_NOOP("ApplicationSettings", "Fonts"));
    add(CHAT_FONT, QT_TRANSLATE_NOOP("ApplicationSettings", "Chat"), "font", QString(),
        {{"objectName", "chat"}, {"preview", true}});
    if (features.desktop) {
        add(INTERFACE_FONT, QT_TRANSLATE_NOOP("ApplicationSettings", "Interface"), "font", QString(),
            {{"objectName", "interface"}, {"preview", true}});
        add(CODE_FONT_FAMILY, QT_TRANSLATE_NOOP("ApplicationSettings", "Code blocks"), "fontFamily", QString(),
            {{"objectName", "codeFontFamily"}, {"preview", true}, {"monospaced", true}});
    }

    section("appearance", QT_TRANSLATE_NOOP("ApplicationSettings", "Appearance"), features.desktop ? "" : QT_TRANSLATE_NOOP("ApplicationSettings", "Themes"),
        "themes", QT_TRANSLATE_NOOP("ApplicationSettings", "Themes"));
    const auto schemeLists = applicationSchemeChoices(AppearanceCatalog::current(), features.desktop);
    if (features.desktop) {
        add(APPEARANCE_DESKTOP_MODE, QT_TRANSLATE_NOOP("ApplicationSettings", "Color scheme"), "choice",
            QStringLiteral("default"), {{"objectName", "appearanceMode"}, {"preview", true},
             {"presentation", "radio"},
             {"choices", QVariantList{
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Light"))}, {"value", QStringLiteral("light")}},
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Dark"))}, {"value", QStringLiteral("dark")}},
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Auto"))}, {"value", QStringLiteral("default")}},
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Server"))}, {"value", QStringLiteral("server")}}}}});
        const auto addSystemScheme = [&](const char* key, const char* title, const char* objectName, bool dark) {
            add(key, title, "choice", QStringLiteral(""),
                 {{"objectName", QString::fromLatin1(objectName)}, {"preview", true},
                  {"enabledKey", QString::fromLatin1(APPEARANCE_DESKTOP_MODE)},
                  {"enabledValues", QVariantList{QStringLiteral("default"), QStringLiteral("server"), dark ? QStringLiteral("dark") : QStringLiteral("light")}},
                  {"forcedDefaultTitle", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Built-in (automatic)"))},
                  {"choices", schemeLists.value(key)}});
        };
        addSystemScheme(APPEARANCE_SYSTEM_LIGHT_SCHEME,
            QT_TRANSLATE_NOOP("ApplicationSettings", "Light color scheme"), "systemLightScheme", false);
        addSystemScheme(APPEARANCE_SYSTEM_DARK_SCHEME,
            QT_TRANSLATE_NOOP("ApplicationSettings", "Dark color scheme"), "systemDarkScheme", true);
        add(APPEARANCE_ROUNDED_CORNERS, QT_TRANSLATE_NOOP("ApplicationSettings", "Rounded corners"),
            "boolean", false, {{"preview", true}, {"objectName", "roundedCorners"}});
        integer(APPEARANCE_CORNER_RADIUS, QT_TRANSLATE_NOOP("ApplicationSettings", "Corner radius"),
            CORNER_RADIUS_DEFAULT, 1, CORNER_RADIUS_MAX, " px",
            {{"preview", true}, {"objectName", "cornerRadius"}, {"enabledKey", APPEARANCE_ROUNDED_CORNERS}});
        integer(APPEARANCE_WINDOW_OFFSET, QT_TRANSLATE_NOOP("ApplicationSettings", "Window offset"),
            WINDOW_OFFSET_DEFAULT, 0, WINDOW_OFFSET_MAX, " px",
            {{"preview", true}, {"objectName", "windowOffset"}, {"enabledKey", APPEARANCE_ROUNDED_CORNERS}});
        add(APPEARANCE_CUSTOM_SCHEMES, "", "string", QString(),
            {{"hidden", true}, {"preview", true}});
    } else {
        add(APPEARANCE_SCHEME, QT_TRANSLATE_NOOP("ApplicationSettings", "Color scheme"), "choice",
            QString::fromLatin1(APPEARANCE_SCHEME_DEFAULT),
            {{"objectName", "appearanceColorScheme"}, {"preview", true},
             {"choices", schemeLists.value(APPEARANCE_SCHEME)}});
    }
    if (features.desktop) {
        add(CHAT_THEME, QT_TRANSLATE_NOOP("ApplicationSettings", "Chat theme"), "choice",
            QString::fromLatin1(CHAT_THEME_DEFAULT),
            {{"objectName", "chatTheme"}, {"preview", true},
             {"choices", QVariantList{
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Modern")}, {"value", QStringLiteral("modern")}},
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Bubble")}, {"value", QStringLiteral("bubble")}}}}});
        integer(CHAT_AVATAR_SIZE, QT_TRANSLATE_NOOP("ApplicationSettings", "Chat avatar size (0 to hide)"),
            48, 0, 48, " px", {{"preview", true}, {"presentation", "spinSlider"}, {"objectName", "chatAvatarSize"}});
        add(TOP_RIGHT_TOOLBAR, QT_TRANSLATE_NOOP("ApplicationSettings", "Contiguous header layout"),
            "boolean", false, {{"preview", true}, {"objectName", "topRightToolbar"}});
        integer(PROFILE_AVATAR_SIZE, QT_TRANSLATE_NOOP("ApplicationSettings", "Profile avatar size"),
            48, 24, 48, " px", {{"preview", true}, {"presentation", "spinSlider"}, {"objectName", "profileAvatarSize"}});
        add(CHAT_STACK_REACTIONS, QT_TRANSLATE_NOOP("ApplicationSettings", "Show reactions above thread replies"),
            "boolean", false, {{"preview", true}});
        add(CHAT_SMOOTH_SCROLL, QT_TRANSLATE_NOOP("ApplicationSettings", "Smooth scrolling"),
            "boolean", true, {{"preview", true}});
        integer(CHAT_BUBBLE_COLUMNS, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum bubble width"),
            CHAT_BUBBLE_COLUMNS_DEFAULT, CHAT_BUBBLE_COLUMNS_MIN, CHAT_BUBBLE_COLUMNS_MAX,
            QT_TRANSLATE_NOOP("ApplicationSettings", " characters"),
            {{"objectName", "bubbleColumns"}, {"preview", true},
             {"enabledKey", QString::fromLatin1(CHAT_THEME)}, {"enabledValue", QStringLiteral("bubble")},
             {"hideWhenDisabled", true}});
        add(CHAT_BUBBLE_WALLPAPER_MODE, QT_TRANSLATE_NOOP("ApplicationSettings", "Chat background"), "choice",
            QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE_DEFAULT),
            {{"objectName", "bubbleWallpaperMode"}, {"preview", true},
             {"enabledKey", QString::fromLatin1(CHAT_THEME)}, {"enabledValue", QStringLiteral("bubble")},
             {"hideWhenDisabled", true}, {"choices", QVariantList{
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Default pattern")}, {"value", QStringLiteral("pattern")}},
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Solid color")}, {"value", QStringLiteral("solid")}},
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Custom image")}, {"value", QStringLiteral("image")}}}}});
        add(CHAT_BUBBLE_WALLPAPER_FILE, QT_TRANSLATE_NOOP("ApplicationSettings", "Background image"), "string",
            QString(), {{"objectName", "bubbleWallpaperFile"}, {"preview", true},
             {"browse", "file"}, {"readOnly", true},
             {"placeholder", QCoreApplication::translate("ApplicationSettings", "Choose an image")},
             {"fileFilter", QCoreApplication::translate("ApplicationSettings", "Images (*.png *.jpg *.jpeg *.webp *.bmp *.gif)")},
             {"description", QCoreApplication::translate("ApplicationSettings", "The image fills the chat area without stretching. If the file is unavailable or cannot be loaded, the default pattern is used.")},
             {"enabledKey", QString::fromLatin1(CHAT_BUBBLE_WALLPAPER_MODE)}, {"enabledValue", QStringLiteral("image")},
             {"hideWhenDisabled", true}});
        add(CHAT_MODERN_WALLPAPER_MODE, QT_TRANSLATE_NOOP("ApplicationSettings", "Chat background"), "choice",
            QStringLiteral("solid"),
            {{"objectName", "modernWallpaperMode"}, {"preview", true},
             {"enabledKey", QString::fromLatin1(CHAT_THEME)}, {"enabledValue", QStringLiteral("modern")},
             {"hideWhenDisabled", true}, {"choices", QVariantList{
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Default pattern")}, {"value", QStringLiteral("pattern")}},
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Solid color")}, {"value", QStringLiteral("solid")}},
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Custom image")}, {"value", QStringLiteral("image")}}}}});
        add(CHAT_MODERN_WALLPAPER_FILE, QT_TRANSLATE_NOOP("ApplicationSettings", "Background image"), "string",
            QString(), {{"objectName", "modernWallpaperFile"}, {"preview", true},
             {"browse", "file"}, {"readOnly", true},
             {"placeholder", QCoreApplication::translate("ApplicationSettings", "Choose an image")},
             {"fileFilter", QCoreApplication::translate("ApplicationSettings", "Images (*.png *.jpg *.jpeg *.webp *.bmp *.gif)")},
             {"description", QCoreApplication::translate("ApplicationSettings", "The image fills the chat area without stretching. If the file is unavailable or cannot be loaded, the default pattern is used.")},
             {"enabledKey", QString::fromLatin1(CHAT_MODERN_WALLPAPER_MODE)}, {"enabledValue", QStringLiteral("image")},
             {"hideWhenDisabled", true}});
    }
    QVariantMap bubbleAlignment{{"objectName", "bubbleAllowTrailing"}, {"preview", true}};
    if (features.desktop) {
        bubbleAlignment.insert("enabledKey", QString::fromLatin1(CHAT_THEME));
        bubbleAlignment.insert("enabledValue", QStringLiteral("bubble"));
        bubbleAlignment.insert("hideWhenDisabled", true);
    }
    add(CHAT_BUBBLE_ALLOW_TRAILING, QT_TRANSLATE_NOOP("ApplicationSettings", "Allow own messages on the opposite side"),
        "boolean", CHAT_BUBBLE_ALLOW_TRAILING_DEFAULT, bubbleAlignment);

    if (features.desktop) {
        section("notifications", QT_TRANSLATE_NOOP("ApplicationSettings", "Notifications"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Message notifications"));
        const auto defaults = desktopNotificationDeliveryDefaults([](const QString& key, const QVariant& fallback) {
            return MLOptions::instance()->value(key, fallback);
        });
        const auto addDelivery = [&](const char* key, const char* title, NotificationDelivery fallback) {
            add(key, title, "choice", int(fallback), {
                {"presentation", QStringLiteral("dependentChecks")},
                {"checkTitles", QStringList{
                    QCoreApplication::translate("ApplicationSettings", "Popup"),
                    QCoreApplication::translate("ApplicationSettings", "Sound")}},
                {"secondCheckAvailable", features.messageNotificationSoundControl},
                {"secondCheckUnavailableDescription", QCoreApplication::translate("ApplicationSettings",
                    "The system controls notification sounds on this platform.")},
                {"choices", QVariantList{
                    QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Off")},
                                {"value", int(NotificationDelivery::Off)}},
                    QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Popup only")},
                                {"value", int(NotificationDelivery::PopupOnly)}},
                    QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Popup and sound")},
                                {"value", int(NotificationDelivery::PopupAndSound)}}}}});
        };
        addDelivery(NOTIFY_DELIVERY_DIRECT, QT_TRANSLATE_NOOP("ApplicationSettings", "Direct and group messages"), defaults.direct);
        addDelivery(NOTIFY_DELIVERY_CHANNEL_MENTIONS, QT_TRANSLATE_NOOP("ApplicationSettings", "Mentions in channels"), defaults.channelMentions);
        addDelivery(NOTIFY_DELIVERY_THREAD_MENTIONS, QT_TRANSLATE_NOOP("ApplicationSettings", "Mentions in threads"), defaults.threadMentions);
        addDelivery(NOTIFY_DELIVERY_FAVORITES, QT_TRANSLATE_NOOP("ApplicationSettings", "All messages in favorite channels"), defaults.favorites);
        addDelivery(NOTIFY_DELIVERY_ALL, QT_TRANSLATE_NOOP("ApplicationSettings", "All messages in unmuted channels"), defaults.allChannels);
        addDelivery(NOTIFY_DELIVERY_FOLLOWED, QT_TRANSLATE_NOOP("ApplicationSettings", "All messages in followed threads"), defaults.followed);
        addDelivery(NOTIFY_DELIVERY_THREAD_TABS, QT_TRANSLATE_NOOP("ApplicationSettings", "Replies in standalone thread tabs"), defaults.threadTabs);
    } else {
        section("notifications", QT_TRANSLATE_NOOP("ApplicationSettings", "Notifications"), QT_TRANSLATE_NOOP("ApplicationSettings", "Channel message notifications"));
        const int legacyMode = MLOptions::instance()->value<int>(CHANNEL_ROOT_NOTIFICATION_MODE,
                                                                CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT);
        add(NOTIFY_CHANNEL_MENTIONS, QT_TRANSLATE_NOOP("ApplicationSettings", "Mentions in channels"), "boolean", true);
        add(NOTIFY_CHANNEL_FAVORITES, QT_TRANSLATE_NOOP("ApplicationSettings", "All messages in favorite channels"), "boolean", legacyMode != 0);
        add(NOTIFY_ALL_CHANNELS, QT_TRANSLATE_NOOP("ApplicationSettings", "All messages in unmuted channels"), "boolean", legacyMode == 2);
        add(NOTIFY_FOLLOWED_THREADS, QT_TRANSLATE_NOOP("ApplicationSettings", "All messages in followed threads"), "boolean", true);
    }

    if (features.desktop) {
        section("composer", QT_TRANSLATE_NOOP("ApplicationSettings", "Composer"), QT_TRANSLATE_NOOP("ApplicationSettings", "Keyboard"));
        add(COMPOSER_SEND_WITH_CTRL_ENTER, QT_TRANSLATE_NOOP("ApplicationSettings", "Send messages with Ctrl+Enter instead of Enter"), "boolean",
            COMPOSER_SEND_WITH_CTRL_ENTER_DEFAULT,
            {{"description", QCoreApplication::translate("ApplicationSettings", "When enabled, Enter inserts a new line and Ctrl+Enter sends the message. Shift+Enter always inserts a new line.")}});
        section("composer", QT_TRANSLATE_NOOP("ApplicationSettings", "Composer"), "");
        integer(COMPOSER_MINIMUM_HEIGHT, QT_TRANSLATE_NOOP("ApplicationSettings", "Minimum input field height"),
            COMPOSER_MINIMUM_HEIGHT_DEFAULT, 0, COMPOSER_MAXIMUM_HEIGHT, QT_TRANSLATE_NOOP("ApplicationSettings", " px"),
            {{"description", QCoreApplication::translate("ApplicationSettings", "0 uses the automatic single-line height. The input field still grows with its contents.")}});
    }

    section("composer", QT_TRANSLATE_NOOP("ApplicationSettings", "Composer"), QT_TRANSLATE_NOOP("ApplicationSettings", "Forwarding"));
    add(FORWARD_WITH_PERMALINK, QT_TRANSLATE_NOOP("ApplicationSettings", "Forward with permalink"), "boolean", FORWARD_WITH_PERMALINK_DEFAULT,
        {{"objectName", "forwardWithPermalink"}, {"description", QCoreApplication::translate("ApplicationSettings", "Enabled: native Mattermost forwarding with a message preview. Disabled: send a standalone copy with its original author recorded. Posts with file attachments currently require permalink forwarding.")}});
    section("composer", QT_TRANSLATE_NOOP("ApplicationSettings", "Composer"), QT_TRANSLATE_NOOP("ApplicationSettings", "Emoji"));
    add(EMOJI_CONVERT_CLASSIC, QT_TRANSLATE_NOOP("ApplicationSettings", "Convert text smileys while typing"),
        "boolean", EMOJI_CONVERT_CLASSIC_DEFAULT, {{"objectName", "convertClassicSmileys"}});
    QVariantList tones;
    for (int tone = 0; tone < EmojiSkinTone::COUNT; ++tone)
        tones.append(QVariantMap{{"title", EmojiSkinTone::descriptionString[tone]}, {"value", tone}});
    add(EMOJI_DEFAULT_SKIN_TONE, QT_TRANSLATE_NOOP("ApplicationSettings", "Default skin tone"), "choice", EMOJI_DEFAULT_SKIN_TONE_DEFAULT,
        {{"choices", tones}});

    add(EMOJI_DEFAULT_GENDER, QT_TRANSLATE_NOOP("ApplicationSettings", "Default gender"), "choice",
        EMOJI_DEFAULT_GENDER_DEFAULT,
        {{"choices", QVariantList{
            QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "No preference")}, {"value", int(EmojiGender::none)}},
            QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Male")}, {"value", int(EmojiGender::male)}},
            QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Female")}, {"value", int(EmojiGender::female)}}}}});

    if (features.desktop) {
        section("attachments", QT_TRANSLATE_NOOP("ApplicationSettings", "Attachments"), QT_TRANSLATE_NOOP("ApplicationSettings", "Downloads"));
        add(DOWNLOAD_LOCATION, QT_TRANSLATE_NOOP("ApplicationSettings", "Download files to"), "string",
            defaultDownloadLocation(),
            {{"browse", "directory"}, {"objectName", "downloadLocationValue"}});
        add(DOWNLOAD_ASK, QT_TRANSLATE_NOOP("ApplicationSettings", "Always ask for save location before starting a download"), "boolean",
            DOWNLOAD_ASK_DEFAULT, {{"objectName", "askLocationCheckBox"}});
        integer(DOWNLOAD_MAX_MB, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum managed download storage"),
            DOWNLOAD_MAX_MB_DEFAULT, 16, 102400, QT_TRANSLATE_NOOP("ApplicationSettings", " MB"),
            {{"description", QCoreApplication::translate("ApplicationSettings", "Applies across accounts. Files are never deleted automatically; free space or use Save as when the limit is reached.")}});
        section("attachments", QT_TRANSLATE_NOOP("ApplicationSettings", "Attachments"), QT_TRANSLATE_NOOP("ApplicationSettings", "Image thumbnails"));
        integer(DOWNLOAD_IMAGE_MAX_WIDTH, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum width"), DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT,
            10, 1000, QT_TRANSLATE_NOOP("ApplicationSettings", " px"));
        integer(DOWNLOAD_IMAGE_MAX_HEIGHT, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum height"), DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT,
            10, 1000, QT_TRANSLATE_NOOP("ApplicationSettings", " px"));
    }
    if (features.androidDownloads) {
        section("attachments", QT_TRANSLATE_NOOP("ApplicationSettings", "Attachments"), QT_TRANSLATE_NOOP("ApplicationSettings", "Downloads"));
        add(DOWNLOAD_ASK, QT_TRANSLATE_NOOP("ApplicationSettings", "Always ask for save location before starting a download"), "boolean",
            DOWNLOAD_ASK_DEFAULT, {{"objectName", "askLocationCheckBox"}});
        integer(DOWNLOAD_MAX_MB, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum managed download storage"),
            DOWNLOAD_MAX_MB_DEFAULT, 16, 102400, QT_TRANSLATE_NOOP("ApplicationSettings", " MB"),
            {{"description", QCoreApplication::translate("ApplicationSettings", "Applies across accounts. Files are never deleted automatically; free space or use Save as when the limit is reached.")}});
    }
    section("attachments", QT_TRANSLATE_NOOP("ApplicationSettings", "Attachments"), QT_TRANSLATE_NOOP("ApplicationSettings", "Image thumbnails"));
    add(DOWNLOAD_IMAGE_PREVIEWS, QT_TRANSLATE_NOOP("ApplicationSettings", "Show media previews"), "boolean",
        DOWNLOAD_IMAGE_PREVIEWS_DEFAULT, {{"objectName", "automaticImagePreviews"}});
    add(DOWNLOAD_EXTERNAL_IMAGES, QT_TRANSLATE_NOOP("ApplicationSettings", "Load external images directly"), "boolean",
        DOWNLOAD_EXTERNAL_IMAGES_DEFAULT, {{"objectName", "directExternalImagePreviews"},
        {"description", QCoreApplication::translate("ApplicationSettings", "When the server image proxy is disabled, allow HTTPS image previews from external sites. Those sites can see your IP address.")}});

    section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"), QT_TRANSLATE_NOOP("ApplicationSettings", "Categories"),
        "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
    if (features.desktop)
        add(SIDEBAR_COMPACT, QT_TRANSLATE_NOOP("ApplicationSettings", "Compact Channels"), "boolean", true);
    add(SHOW_UNREAD_IN_COLLAPSED, QT_TRANSLATE_NOOP("ApplicationSettings", "Show unread chats in collapsed categories"), "boolean", false);
    if (features.desktop) {
        section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"), QT_TRANSLATE_NOOP("ApplicationSettings", "Channels"),
            "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
        integer(CHANNEL_TREE_DAYS, QT_TRANSLATE_NOOP("ApplicationSettings", "Thread history (days)"), 7, 0, 60, "",
            {{"description", QCoreApplication::translate("ApplicationSettings", "Hide threads older than this many days. Zero shows up to 60 days.")}});
        section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"), QT_TRANSLATE_NOOP("ApplicationSettings", "Unread mode"),
            "general", QT_TRANSLATE_NOOP("ApplicationSettings", "General"));
        add(UNREAD_MODE_IGNORE_WHILE_FILTERING, QT_TRANSLATE_NOOP("ApplicationSettings", "Ignore while filtering"), "boolean",
            UNREAD_MODE_IGNORE_WHILE_FILTERING_DEFAULT,
            {{"description", QCoreApplication::translate("ApplicationSettings", "While text is entered in the channel filter, show matching read channels too. Clearing the text restores Unread mode.")}});

        section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"), "",
            "activity", QT_TRANSLATE_NOOP("ApplicationSettings", "Activity"));
        add(ACTIVITY_COMPACT, QT_TRANSLATE_NOOP("ApplicationSettings", "Compact Activity"), "boolean", ACTIVITY_COMPACT_DEFAULT);
        section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"), QT_TRANSLATE_NOOP("ApplicationSettings", "Categories"),
            "activity", QT_TRANSLATE_NOOP("ApplicationSettings", "Activity"));
    } else {
        section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"), QT_TRANSLATE_NOOP("ApplicationSettings", "Activity"));
    }
    static_assert(std::size(ActivitySettings) < 31);
    add(ACTIVITY_CATEGORY_ORDER, "", "string", QString(), {{"hidden", true}});
    integer(ACTIVITY_DIVIDERS, "", -1, -1, (1 << (std::size(ActivitySettings) - 1)) - 1, "", {{"hidden", true}});
    const char* categories[] = {
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread direct messages"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread group messages"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread threads"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread channel mentions"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Manually marked unread"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread muted channel mentions"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread channels"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Direct messages"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Group messages"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Followed threads"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Mentions"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Urgent mentions"),
        QT_TRANSLATE_NOOP("ApplicationSettings", "Unread personal mentions"),
    };
    static_assert(std::size(categories) == std::size(ActivitySettings));
    const QStringList headings {
        tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Priority")),
        tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Show first")),
        tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Category"))
    };
    for (size_t i = 0; i < std::size(categories); ++i) {
        const auto& setting = ActivitySettings[i];
        add(setting.enabled, categories[i], "boolean", setting.enabledDefault, {{"hidden", true}});
        integer(setting.priority, categories[i], setting.priorityDefault, 1, 99, "",
                {{"checkKey", setting.enabled}, {"presentation", "pairedCheck"}, {"headings", headings},
                 {"dividerKey", ACTIVITY_DIVIDERS}, {"orderKey", ACTIVITY_CATEGORY_ORDER}});
    }
    if (features.desktop) {
        section("navigation", QT_TRANSLATE_NOOP("ApplicationSettings", "Navigation"),
                QT_TRANSLATE_NOOP("ApplicationSettings", "Threads"));
        add(ThreadNavigation::messageClickKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Open a thread when clicking a message"),
            "boolean", true, {{"objectName", "openThreadOnMessageClick"}});
        add(ThreadNavigation::currentTabKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Open threads in the current tab"),
            "boolean", false, {{"objectName", "openThreadsInCurrentTab"}});
        add(ThreadNavigation::middleClickKey, QT_TRANSLATE_NOOP("ApplicationSettings", "Open threads in a new tab with middle-click"),
            "boolean", true, {{"objectName", "middleClickThreadInNewTab"}});
    } else {
        section("sidebar", QT_TRANSLATE_NOOP("ApplicationSettings", "Sidebar"),
                QT_TRANSLATE_NOOP("ApplicationSettings", "Threads"));
    }
    integer(THREAD_AUTO_UNFOLLOW_DAYS,
        QT_TRANSLATE_NOOP("ApplicationSettings", "Auto-unfollow after (days, 0 = off)"),
        0, 0, THREAD_AUTO_UNFOLLOW_MAX_DAYS, "",
        {{"description", QCoreApplication::translate("ApplicationSettings", "Counts from when you followed the thread or last posted in it, whichever came later. For existing threads, counts from your last post or first discovery if you never posted. Unread replies do not prevent unfollowing. Applies to all connected accounts and affects all devices.")}});
    add(OPEN_UNREAD_CONVERSATION_THREAD,
        QT_TRANSLATE_NOOP("ApplicationSettings", "Automatically open threads when navigating to a root message"),
        "boolean", OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT,
        {{"objectName", "openUnreadConversationThread"}});
    if (features.desktop) {
        section("navigation", QT_TRANSLATE_NOOP("ApplicationSettings", "Navigation"),
                QT_TRANSLATE_NOOP("ApplicationSettings", "Thread sidebar"));
        add(THREAD_SIDEBAR_FOLLOWS_CHANNEL, QT_TRANSLATE_NOOP("ApplicationSettings", "Keep the thread pane in the current conversation"), "boolean",
            THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT,
            {{"objectName", "threadSidebarFollowsChannel"}, {"description", QCoreApplication::translate("ApplicationSettings", "Switching channels or direct/group messages closes an unrelated thread pane. Opening a thread also switches to its parent conversation unless the active tab is pinned.")}});
        add(THREAD_SIDEBAR_RESIZE_WINDOW, QT_TRANSLATE_NOOP("ApplicationSettings", "Resize window when opening and closing threads"), "boolean",
            THREAD_SIDEBAR_RESIZE_WINDOW_DEFAULT,
            {{"objectName", "threadSidebarResizeWindow"}, {"description", QCoreApplication::translate("ApplicationSettings", "Keep the channel width when opening or closing a docked thread, as far as the screen allows. Turn off to split the available space without resizing the main window.")}});
    }

    if (features.desktop) {
        section("sounds", QT_TRANSLATE_NOOP("ApplicationSettings", "Sounds"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Theme"));
        add("sounds/theme", QT_TRANSLATE_NOOP("ApplicationSettings", "Sound theme"), "choice",
            QStringLiteral("quiet"), {{"choices", QVariantList{
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Quiet chimes"))}, {"value", QStringLiteral("quiet")}},
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Minimal tones"))}, {"value", QStringLiteral("minimal")}},
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "System sounds"))}, {"value", QStringLiteral("system")}},
                QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Silent"))}, {"value", QStringLiteral("silent")}}}},
                {"description", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Message sounds follow system notifications. Custom sounds require native notification sound support; otherwise the system retains control. The incoming call ringtone is separate."))}});
        integer("sounds/volume", QT_TRANSLATE_NOOP("ApplicationSettings", "Volume"), 45, 0, 100,
                QT_TRANSLATE_NOOP("ApplicationSettings", " %"),
                {{"step", 5}, {"presentation", "slider"}, {"objectName", "soundVolume"},
                 {"description", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Controls local and custom WAV sounds, not the system theme volume."))}});
        section("sounds", QT_TRANSLATE_NOOP("ApplicationSettings", "Sounds"),
            QT_TRANSLATE_NOOP("ApplicationSettings", "Events"));
        const struct { SoundEvent event; const char* title; } events[] = {
            {SoundEvent::Message, QT_TRANSLATE_NOOP("ApplicationSettings", "Incoming message")},
            {SoundEvent::Favorite, QT_TRANSLATE_NOOP("ApplicationSettings", "Favorite conversation")},
            {SoundEvent::Mention, QT_TRANSLATE_NOOP("ApplicationSettings", "Mention")},
            {SoundEvent::PersonalMention, QT_TRANSLATE_NOOP("ApplicationSettings", "Personal mention")},
            {SoundEvent::KTalk, QT_TRANSLATE_NOOP("ApplicationSettings", "KTalk meeting")},
            {SoundEvent::IncomingCall, QT_TRANSLATE_NOOP("ApplicationSettings", "Incoming call")},
            {SoundEvent::Sent, QT_TRANSLATE_NOOP("ApplicationSettings", "Message sent")},
            {SoundEvent::Missed, QT_TRANSLATE_NOOP("ApplicationSettings", "Missed call")},
            {SoundEvent::Declined, QT_TRANSLATE_NOOP("ApplicationSettings", "Call declined")}
        };
        for (const auto& event : events) {
            const auto modeKey = soundModeKey(event.event).toLatin1();
            const auto fileKey = soundFileKey(event.event).toLatin1();
            QVariantList choices;
            if (event.event == SoundEvent::PersonalMention)
                choices.append(QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Same as mention"))}, {"value", QStringLiteral("inherit")}});
            choices.append(QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Theme default"))}, {"value", QStringLiteral("theme")}});
            choices.append(QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Off"))}, {"value", QStringLiteral("off")}});
            choices.append(QVariantMap{{"title", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Custom WAV"))}, {"value", QStringLiteral("custom")}});
            add(modeKey.constData(), event.title, "choice", defaultSoundMode(event.event),
                {{"choices", choices}, {"actionTitle", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "Preview"))}});
            add(fileKey.constData(), QT_TRANSLATE_NOOP("ApplicationSettings", "Sound file"), "string", QString(),
                {{"browse", QStringLiteral("file")}, {"fileFilter", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "WAV audio (*.wav)"))},
                 {"enabledKey", QString::fromLatin1(modeKey)}, {"enabledValue", QStringLiteral("custom")}, {"hideWhenDisabled", true},
                 {"description", tr(QT_TRANSLATE_NOOP("ApplicationSettings", "16-bit PCM WAV, mono or stereo, at most 30 seconds and 8 MB."))}});
        }
    }

    section("connection", QT_TRANSLATE_NOOP("ApplicationSettings", "Connection"), QT_TRANSLATE_NOOP("ApplicationSettings", "HTTP fallback"));
    integer(REALTIME_FALLBACK_POST_SECONDS, QT_TRANSLATE_NOOP("ApplicationSettings", "Open conversations"), REALTIME_FALLBACK_POST_SECONDS_DEFAULT,
        1, 86400, QT_TRANSLATE_NOOP("ApplicationSettings", " s"), {{"objectName", "fallbackPostSeconds"}, {"description", QCoreApplication::translate("ApplicationSettings", "Polling stops automatically when WebSocket delivery is restored.")}});
    integer(REALTIME_FALLBACK_ACTIVITY_SECONDS, QT_TRANSLATE_NOOP("ApplicationSettings", "Other channel unread counts"), REALTIME_FALLBACK_ACTIVITY_SECONDS_DEFAULT,
        1, 86400, QT_TRANSLATE_NOOP("ApplicationSettings", " s"), {{"objectName", "fallbackActivitySeconds"}, {"description", QCoreApplication::translate("ApplicationSettings", "Only activity and membership counters are refreshed, without downloading message history.")}});

    if (features.ai) {
        section("ai", QT_TRANSLATE_NOOP("ApplicationSettings", "AI"), QT_TRANSLATE_NOOP("ApplicationSettings", "Agent"));
        add(AI_AGENT_ENABLED, QT_TRANSLATE_NOOP("ApplicationSettings", "Enable AI agent integration"), "boolean", AI_AGENT_ENABLED_DEFAULT,
            {{"objectName", "aiAgentEnabled"}, {"description", QCoreApplication::translate("ApplicationSettings", "Disabled by default. The ACP agent is launched only from an AI thread. MatterLeast passes a thread-scoped MCP server automatically.")}});
        add(AI_AGENT_COMMAND, QT_TRANSLATE_NOOP("ApplicationSettings", "ACP agent executable"), "string", QStringLiteral("hermes"),
            {{"objectName", "aiAgentCommand"}, {"browse", "file"}, {"enabledKey", QString::fromLatin1(AI_AGENT_ENABLED)}});
        add(AI_AGENT_ARGUMENTS, QT_TRANSLATE_NOOP("ApplicationSettings", "Arguments"), "string", QStringLiteral("acp"),
            {{"objectName", "aiAgentArguments"}, {"enabledKey", QString::fromLatin1(AI_AGENT_ENABLED)},
             {"description", QCoreApplication::translate("ApplicationSettings", "Example: hermes + acp. Agent credentials, providers and models are configured in the agent itself; MatterLeast does not read or store API keys.")}});
    }
    if (!features.updateChannelDefault.isEmpty()) {
        section("updates", QT_TRANSLATE_NOOP("ApplicationSettings", "Updates"), QT_TRANSLATE_NOOP("ApplicationSettings", "Update checks"));
        add("updates/automatic", QT_TRANSLATE_NOOP("ApplicationSettings", "Check for updates automatically"), "boolean", true,
            {{"objectName", "updatesAutomatic"}});
        add("updates/channel", QT_TRANSLATE_NOOP("ApplicationSettings", "Update channel"), "choice", features.updateChannelDefault,
            {{"objectName", "updatesChannel"}, {"choices", QVariantList{
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Stable")}, {"value", QStringLiteral("stable")}},
                QVariantMap{{"title", QCoreApplication::translate("ApplicationSettings", "Nightly")}, {"value", QStringLiteral("nightly")}}}},
             {"description", QCoreApplication::translate("ApplicationSettings", "Nightly builds receive newer, less-tested updates. Your explicit channel selection is preserved across updates.")}});
    }
    section("cache", QT_TRANSLATE_NOOP("ApplicationSettings", "Cache"), QT_TRANSLATE_NOOP("ApplicationSettings", "Attachment files"));
    integer(CACHE_SIZE_MB, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum disk cache"), CACHE_SIZE_MB_DEFAULT, 16, 102400, QT_TRANSLATE_NOOP("ApplicationSettings", " MB"));
    section("cache", QT_TRANSLATE_NOOP("ApplicationSettings", "Cache"), QT_TRANSLATE_NOOP("ApplicationSettings", "Post cache on disk"));
    integer(POST_CACHE_DISK_CHANNEL_IDLE_HOURS, QT_TRANSLATE_NOOP("ApplicationSettings", "Keep channels opened within"), POST_CACHE_DISK_CHANNEL_IDLE_HOURS_DEFAULT, 1, 720, QT_TRANSLATE_NOOP("ApplicationSettings", " h"));
    integer(POST_CACHE_DISK_MAX_MB, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum compressed payload"), POST_CACHE_DISK_MAX_MB_DEFAULT, 64, 102400, QT_TRANSLATE_NOOP("ApplicationSettings", " MB"));
    integer(POST_CACHE_DISK_MAX_POSTS, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum posts"), POST_CACHE_DISK_MAX_POSTS_DEFAULT, 100, 1000000);
    integer(POST_CACHE_DISK_MAX_THREAD_REPLIES, QT_TRANSLATE_NOOP("ApplicationSettings", "Maximum replies per thread"), POST_CACHE_DISK_MAX_THREAD_REPLIES_DEFAULT, 10, 100000);
    integer(POST_CACHE_DISK_MAINTENANCE_MINUTES, QT_TRANSLATE_NOOP("ApplicationSettings", "Maintenance interval"), POST_CACHE_DISK_MAINTENANCE_MINUTES_DEFAULT, 1, 1440, QT_TRANSLATE_NOOP("ApplicationSettings", " min"));
    section("cache", QT_TRANSLATE_NOOP("ApplicationSettings", "Cache"), QT_TRANSLATE_NOOP("ApplicationSettings", "Post cache in memory"));
    integer(POST_CACHE_MEMORY_CHANNEL_IDLE_MINUTES, QT_TRANSLATE_NOOP("ApplicationSettings", "Keep channels opened within"), POST_CACHE_MEMORY_CHANNEL_IDLE_MINUTES_DEFAULT, 1, 1440, QT_TRANSLATE_NOOP("ApplicationSettings", " min"),
        {{"description", QCoreApplication::translate("ApplicationSettings", "Post caches are admitted by channel recency, not message activity.")}});
    integer(POST_CACHE_MEMORY_HARD_MB, QT_TRANSLATE_NOOP("ApplicationSettings", "Hard accounted limit"), POST_CACHE_MEMORY_HARD_MB_DEFAULT, 64, 32768, QT_TRANSLATE_NOOP("ApplicationSettings", " MB"));
    integer(POST_CACHE_MEMORY_TARGET_MB, QT_TRANSLATE_NOOP("ApplicationSettings", "Trim target after pressure"), POST_CACHE_MEMORY_TARGET_MB_DEFAULT, 32, 32768, QT_TRANSLATE_NOOP("ApplicationSettings", " MB"),
        {{"maximumKey", QString::fromLatin1(POST_CACHE_MEMORY_HARD_MB)}});
    integer(POST_CACHE_MEMORY_POST_TTL_MINUTES, QT_TRANSLATE_NOOP("ApplicationSettings", "Cold post idle TTL"), POST_CACHE_MEMORY_POST_TTL_MINUTES_DEFAULT, 1, 1440, QT_TRANSLATE_NOOP("ApplicationSettings", " min"));
    integer(POST_CACHE_MEMORY_SWEEP_SECONDS, QT_TRANSLATE_NOOP("ApplicationSettings", "Sweep interval"), POST_CACHE_MEMORY_SWEEP_SECONDS_DEFAULT, 5, 3600, QT_TRANSLATE_NOOP("ApplicationSettings", " s"));
    return result;
}
}

SettingsForm::Form* createApplicationSettings(QObject* parent, const ApplicationSettingsFeatures& features)
{
    auto* options = MLOptions::instance();
    if (features.desktop)
        AppearanceScheme::migrateDesktopMode();
    return new SettingsForm::Form(descriptors(features),
        [options](const QVariantMap& field) {
            return options->value(field.value("key").toString(), field.value("default"));
        },
        [options](const QVariantMap& changes) {
            // Preserve the cache invariant for synchronous option observers.
            // When lowering the hard bound, publish the lower target first;
            // when raising it, publish the hard bound first.
            const QString hard = QString::fromLatin1(POST_CACHE_MEMORY_HARD_MB);
            const QString target = QString::fromLatin1(POST_CACHE_MEMORY_TARGET_MB);
            if (changes.contains(hard) && changes.contains(target)
                && changes.value(hard).toInt() < options->value<int>(hard, POST_CACHE_MEMORY_HARD_MB_DEFAULT)) {
                options->setValue(target, changes.value(target));
                options->setValue(hard, changes.value(hard));
            } else {
                if (changes.contains(hard)) options->setValue(hard, changes.value(hard));
                if (changes.contains(target)) options->setValue(target, changes.value(target));
            }
            // Restore interface first, since an unset chat font inherits it.
            const QString interfaceFont = QString::fromLatin1(INTERFACE_FONT);
            if (changes.contains(interfaceFont))
                options->setValue(interfaceFont, changes.value(interfaceFont));
            for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
                if (it.key() == hard || it.key() == target || it.key() == interfaceFont)
                    continue;
                if (it.key() == QLatin1String(AI_AGENT_COMMAND) || it.key() == QLatin1String(AI_AGENT_ARGUMENTS))
                    options->setValue(it.key(), it.value().toString().trimmed());
                else
                    options->setValue(it.key(), it.value());
            }
            return options->persistenceHealthy();
        }, false, parent);
}

} // namespace Mattermost
