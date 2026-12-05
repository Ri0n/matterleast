// SPDX-License-Identifier: MIT
#include "ApplicationSettings.h"
#include "MLOptions.h"
#include "Settings.h"

#include "backend/emoji/EmojiDefs.h"
#include <QCoreApplication>
#include <QStandardPaths>

namespace Mattermost {
namespace {
QString tr(const char* text) { return QCoreApplication::translate("ApplicationSettings", text); }

QVariantList descriptors(const ApplicationSettingsFeatures& features)
{
    QVariantList result;
    QString page, pageTitle, group;
    const auto section = [&](const char* id, const char* title, const char* heading) {
        page = QString::fromLatin1(id);
        pageTitle = tr(title);
        group = tr(heading);
    };
    const auto add = [&](const char* key, const char* title, const char* type,
                         const QVariant& fallback, const QVariantMap& extras) {
        QVariantMap field{{"key", QString::fromLatin1(key)}, {"title", tr(title)},
            {"type", QString::fromLatin1(type)}, {"default", fallback}, {"page", page},
            {"pageTitle", pageTitle}, {"group", group}};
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

    if (features.desktop) {
        section("attachments", "Attachments", "Downloads");
        add(DOWNLOAD_LOCATION, "Download files to", "string",
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
            {{"browse", "directory"}, {"objectName", "downloadLocationValue"}});
        add(DOWNLOAD_ASK, "Always ask for save location before starting a download", "boolean",
            DOWNLOAD_ASK_DEFAULT, {{"objectName", "askLocationCheckBox"}});
        section("attachments", "Attachments", "Image thumbnails");
        integer(DOWNLOAD_IMAGE_MAX_WIDTH, "Maximum width", DOWNLOAD_IMAGE_MAX_WIDTH_DEFAULT,
            10, 1000, " px");
        integer(DOWNLOAD_IMAGE_MAX_HEIGHT, "Maximum height", DOWNLOAD_IMAGE_MAX_HEIGHT_DEFAULT,
            10, 1000, " px");
        section("composer", "Composer", "Keyboard");
        add(COMPOSER_SEND_WITH_CTRL_ENTER, "Send messages with Ctrl+Enter instead of Enter", "boolean",
            COMPOSER_SEND_WITH_CTRL_ENTER_DEFAULT,
            {{"description", tr("When enabled, Enter inserts a new line and Ctrl+Enter sends the message. Shift+Enter always inserts a new line.")}});
    }

    section("composer", "Composer", "Forwarding");
    add(FORWARD_WITH_PERMALINK, "Forward with permalink", "boolean", FORWARD_WITH_PERMALINK_DEFAULT,
        {{"objectName", "forwardWithPermalink"}, {"description", tr("Enabled: native Mattermost forwarding with a message preview. Disabled: send a standalone copy with its original author recorded. Posts with file attachments currently require permalink forwarding.")}});
    if (features.ai) {
        section("ai", "AI", "Agent");
        add(AI_AGENT_ENABLED, "Enable AI agent integration", "boolean", AI_AGENT_ENABLED_DEFAULT,
            {{"objectName", "aiAgentEnabled"}, {"description", tr("Disabled by default. The ACP agent is launched only from an AI thread. MatterLeast passes a thread-scoped MCP server automatically.")}});
        add(AI_AGENT_COMMAND, "ACP agent executable", "string", QStringLiteral("hermes"),
            {{"objectName", "aiAgentCommand"}, {"browse", "file"}, {"enabledKey", QString::fromLatin1(AI_AGENT_ENABLED)}});
        add(AI_AGENT_ARGUMENTS, "Arguments", "string", QStringLiteral("acp"),
            {{"objectName", "aiAgentArguments"}, {"enabledKey", QString::fromLatin1(AI_AGENT_ENABLED)},
             {"description", tr("Example: hermes + acp. Agent credentials, providers and models are configured in the agent itself; MatterLeast does not read or store API keys.")}});
    }
    if (!features.updateChannelDefault.isEmpty()) {
        section("updates", "Updates", "Update checks");
        add("updates/automatic", "Check for updates automatically", "boolean", true,
            {{"objectName", "updatesAutomatic"}});
        add("updates/channel", "Update channel", "choice", features.updateChannelDefault,
            {{"objectName", "updatesChannel"}, {"choices", QVariantList{
                QVariantMap{{"title", tr("Stable")}, {"value", QStringLiteral("stable")}},
                QVariantMap{{"title", tr("Nightly")}, {"value", QStringLiteral("nightly")}}}},
             {"description", tr("Nightly builds receive newer, less-tested updates. Your explicit channel selection is preserved across updates.")}});
    }
    if (features.desktop) {
        section("sidebar", "Sidebar", "Unread mode");
        add(UNREAD_MODE_IGNORE_WHILE_FILTERING, "Ignore while filtering", "boolean",
            UNREAD_MODE_IGNORE_WHILE_FILTERING_DEFAULT,
            {{"description", tr("While text is entered in the channel filter, show matching read channels too. Clearing the text restores Unread mode.")}});
        section("sidebar", "Sidebar", "Thread sidebar");
        add(THREAD_SIDEBAR_FOLLOWS_CHANNEL, "Keep the thread pane in the current conversation", "boolean",
            THREAD_SIDEBAR_FOLLOWS_CHANNEL_DEFAULT,
            {{"objectName", "threadSidebarFollowsChannel"}, {"description", tr("Switching channels or direct/group messages closes an unrelated thread pane. Opening a thread also switches to its parent conversation unless the active tab is pinned. Middle-click opens only a separate tab.")}});
    }

    section("notifications", "Notifications", "Channel message notifications");
    add(CHANNEL_ROOT_NOTIFICATION_MODE, "Notify about messages in channels", "choice",
        CHANNEL_ROOT_NOTIFICATION_MODE_DEFAULT,
        {{"objectName", "channelRootNotificationMode"}, {"choices", QVariantList{
            QVariantMap{{"title", tr("Only when I'm explicitly mentioned")}, {"value", 0}},
            QVariantMap{{"title", tr("When I'm mentioned or for all messages in favorite channels")}, {"value", 1}},
            QVariantMap{{"title", tr("For all messages in unmuted channels")}, {"value", 2}}}},
         {"description", tr("Applies to new top-level messages. Muted channels remain silent. Direct/group messages and thread replies use their existing rules.")}});
    section("connection", "Connection", "HTTP fallback");
    integer(REALTIME_FALLBACK_POST_SECONDS, "Open conversations", REALTIME_FALLBACK_POST_SECONDS_DEFAULT,
        1, 86400, " s", {{"objectName", "fallbackPostSeconds"}, {"description", tr("Polling stops automatically when WebSocket delivery is restored.")}});
    integer(REALTIME_FALLBACK_ACTIVITY_SECONDS, "Other channel unread counts", REALTIME_FALLBACK_ACTIVITY_SECONDS_DEFAULT,
        1, 86400, " s", {{"objectName", "fallbackActivitySeconds"}, {"description", tr("Only activity and membership counters are refreshed, without downloading message history.")}});

    if (features.desktop) {
        section("appearance", "Appearance", "Chat");
        add(THREAD_RELATIVE_TIMESTAMPS, "Time in threads", "choice", THREAD_RELATIVE_TIMESTAMPS_DEFAULT,
            {{"objectName", "threadTimestampFormat"}, {"choices", QVariantList{
                QVariantMap{{"title", tr("Relative (e.g. 5 minutes ago)")}, {"value", true}},
                QVariantMap{{"title", tr("Clock time (same as channels)")}, {"value", false}}}}});
    }
    section("appearance", "Appearance", "Emoji");
    QVariantList tones;
    for (int tone = 0; tone < EmojiSkinTone::COUNT; ++tone)
        tones.append(QVariantMap{{"title", EmojiSkinTone::descriptionString[tone]}, {"value", tone}});
    add(EMOJI_DEFAULT_SKIN_TONE, "Default skin tone", "choice", EMOJI_DEFAULT_SKIN_TONE_DEFAULT,
        {{"choices", tones}, {"description", tr("Used by default for emoji that support skin tones. The picker can override it for a particular selection.")}});

    section("cache", "Cache", "Attachment files");
    integer(CACHE_SIZE_MB, "Maximum disk cache", CACHE_SIZE_MB_DEFAULT, 16, 102400, " MB");
    section("cache", "Cache", "Post cache on disk");
    integer(POST_CACHE_DISK_CHANNEL_IDLE_HOURS, "Keep channels opened within", POST_CACHE_DISK_CHANNEL_IDLE_HOURS_DEFAULT, 1, 720, " h");
    integer(POST_CACHE_DISK_MAX_MB, "Maximum compressed payload", POST_CACHE_DISK_MAX_MB_DEFAULT, 64, 102400, " MB");
    integer(POST_CACHE_DISK_MAX_POSTS, "Maximum posts", POST_CACHE_DISK_MAX_POSTS_DEFAULT, 100, 1000000);
    integer(POST_CACHE_DISK_MAX_THREAD_REPLIES, "Maximum replies per thread", POST_CACHE_DISK_MAX_THREAD_REPLIES_DEFAULT, 10, 100000);
    integer(POST_CACHE_DISK_MAINTENANCE_MINUTES, "Maintenance interval", POST_CACHE_DISK_MAINTENANCE_MINUTES_DEFAULT, 1, 1440, " min");
    section("cache", "Cache", "Post cache in memory");
    integer(POST_CACHE_MEMORY_CHANNEL_IDLE_MINUTES, "Keep channels opened within", POST_CACHE_MEMORY_CHANNEL_IDLE_MINUTES_DEFAULT, 1, 1440, " min",
        {{"description", tr("Post caches are admitted by channel recency, not message activity.")}});
    integer(POST_CACHE_MEMORY_HARD_MB, "Hard accounted limit", POST_CACHE_MEMORY_HARD_MB_DEFAULT, 64, 32768, " MB");
    integer(POST_CACHE_MEMORY_TARGET_MB, "Trim target after pressure", POST_CACHE_MEMORY_TARGET_MB_DEFAULT, 32, 32768, " MB",
        {{"maximumKey", QString::fromLatin1(POST_CACHE_MEMORY_HARD_MB)}});
    integer(POST_CACHE_MEMORY_POST_TTL_MINUTES, "Cold post idle TTL", POST_CACHE_MEMORY_POST_TTL_MINUTES_DEFAULT, 1, 1440, " min");
    integer(POST_CACHE_MEMORY_SWEEP_SECONDS, "Sweep interval", POST_CACHE_MEMORY_SWEEP_SECONDS_DEFAULT, 5, 3600, " s");
    return result;
}
}

SettingsForm::Form* createApplicationSettings(QObject* parent, const ApplicationSettingsFeatures& features)
{
    auto* options = MLOptions::instance();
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
            for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
                if (it.key() == hard || it.key() == target)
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
