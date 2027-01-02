add_executable(application-font-test
    ApplicationFontTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/settings-form/WidgetsRenderer.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/ApplicationFont.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/ApplicationAppearance.cpp")
target_include_directories(application-font-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(application-font-test PRIVATE
    matterleast-settings Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME application-font-test COMMAND application-font-test)
set_tests_properties(application-font-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

include(headless-models/CMakeLists.txt)
include(headless-runtime/CMakeLists.txt)

if(TARGET matterleast-qite)
    # Exercise the pinned upstream scheduler tests in our Qt5/Qt6 matrix.
    add_executable(qite-animation-test "${matterleast_qite_SOURCE_DIR}/tests/animation.cpp")
    target_link_libraries(qite-animation-test PRIVATE matterleast-qite Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME qite-animation-test COMMAND qite-animation-test)
    set_tests_properties(qite-animation-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 20)
endif()

# First run uses the real Servers tab and transient QtCore connection states.
# All account/Widgets code is shared with the production object library.
if(TARGET matterleast-widgets)
    add_executable(servers-workspace-page-test ServersWorkspacePageTest.cpp)
    target_link_libraries(servers-workspace-page-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME servers-workspace-page-test COMMAND servers-workspace-page-test)
    set_tests_properties(servers-workspace-page-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_executable(tray-window-controller-test TrayWindowControllerTest.cpp)
target_include_directories(tray-window-controller-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(tray-window-controller-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME tray-window-controller-test COMMAND tray-window-controller-test)
set_tests_properties(tray-window-controller-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Test taskbar attention routing and the notification call sites without a
# window manager. Actual focus and stacking require a desktop session.
add_executable(notification-passive-focus-test NotificationPassiveFocusTest.cpp)
target_include_directories(notification-passive-focus-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_compile_definitions(notification-passive-focus-test PRIVATE
    MATTERLEAST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(notification-passive-focus-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME notification-passive-focus-test COMMAND notification-passive-focus-test)

# A contextual thread pane follows the active conversation unless the tab is pinned.
# Session-only typing activity is shared between visible channel/thread widgets.
add_executable(notification-message-owner-test
    NotificationMessageOwnerTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/notifications/NotificationManager.cpp"
    "${CMAKE_SOURCE_DIR}/sources/notifications/SoundThemeAudio.cpp")
target_include_directories(notification-message-owner-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
# Test the actual tray fallback without a native notification daemon or
# local audio playback. The sound policy still uses the production options.
target_link_libraries(notification-message-owner-test PRIVATE
    matterleast-settings Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME notification-message-owner-test COMMAND notification-message-owner-test)
set_tests_properties(notification-message-owner-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(typing-activity-state-test TypingActivityStateTest.cpp)
target_include_directories(typing-activity-state-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(typing-activity-state-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME typing-activity-state-test COMMAND typing-activity-state-test)

# Voice message policy never has an arbitrary time cutoff: it bounds only
# encoded file bytes and requires a genuinely empty, idle composer.
add_executable(voice-recording-policy-test VoiceRecordingPolicyTest.cpp)
target_include_directories(voice-recording-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(voice-recording-policy-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME voice-recording-policy-test COMMAND voice-recording-policy-test)

# Attachment saves must never escape the selected directory or overwrite
# an existing file when remote names collide.
add_executable(attachment-save-paths-test AttachmentSavePathsTest.cpp)
target_include_directories(attachment-save-paths-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(attachment-save-paths-test PRIVATE
    matterleast-core Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Sql)
add_test(NAME attachment-save-paths-test COMMAND attachment-save-paths-test)

# The official forward flow submits a permalink (not copied message data)
# and restricts private/DM/GM posts to their original conversation.
add_executable(post-forward-policy-test PostForwardPolicyTest.cpp
)
target_include_directories(post-forward-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(post-forward-policy-test PRIVATE matterleast-core
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME post-forward-policy-test COMMAND post-forward-policy-test)
set_tests_properties(post-forward-policy-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The Qt dialog keeps forwarded post data independent from the virtualized
# chat row and must never expose other destinations for private origins.
if(TARGET matterleast-widgets)
    add_executable(forward-post-dialog-test ForwardPostDialogTest.cpp)
    target_link_libraries(forward-post-dialog-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME forward-post-dialog-test COMMAND forward-post-dialog-test)
    set_tests_properties(forward-post-dialog-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The shared attachment list drives compact presentation in both post themes
# and interactive quotes, with justified grids for multiple images.
if(TARGET matterleast-widgets)
    add_executable(post-attachment-list-compact-test
        PostAttachmentListCompactTest.cpp)
    target_compile_definitions(post-attachment-list-compact-test PRIVATE
        MATTERLEAST_EXPECT_MULTIMEDIA=$<BOOL:${BUILD_MULTIMEDIA}>)
    target_link_libraries(post-attachment-list-compact-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME post-attachment-list-compact-test
        COMMAND post-attachment-list-compact-test)
    set_tests_properties(post-attachment-list-compact-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_executable(thread-sidebar-context-policy-test ThreadSidebarContextPolicyTest.cpp)
target_include_directories(thread-sidebar-context-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(thread-sidebar-context-policy-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME thread-sidebar-context-policy-test COMMAND thread-sidebar-context-policy-test)

# Official Mattermost desktop activity cadence, independent of WebSocket and OS.
add_executable(presence-activity-policy-test PresenceActivityPolicyTest.cpp)
target_include_directories(presence-activity-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(presence-activity-policy-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME presence-activity-policy-test COMMAND presence-activity-policy-test)

add_executable(desktop-post-freshness-policy-test
    DesktopPostFreshnessPolicyTest.cpp)
target_include_directories(desktop-post-freshness-policy-test
    PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(desktop-post-freshness-policy-test
    PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME desktop-post-freshness-policy-test
    COMMAND desktop-post-freshness-policy-test)

add_executable(root-notification-policy-test
    RootNotificationPolicyTest.cpp
)
target_include_directories(root-notification-policy-test
    PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(root-notification-policy-test
    PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME root-notification-policy-test COMMAND root-notification-policy-test)

add_executable(notification-sound-theme-test
    NotificationSoundThemeTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/notifications/SoundThemeFiles.cpp")
target_include_directories(notification-sound-theme-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(notification-sound-theme-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME notification-sound-theme-test COMMAND notification-sound-theme-test)

add_executable(sidebar-conversation-search-policy-test
    SidebarConversationSearchPolicyTest.cpp
)
target_include_directories(sidebar-conversation-search-policy-test
    PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(sidebar-conversation-search-policy-test
    PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME sidebar-conversation-search-policy-test
    COMMAND sidebar-conversation-search-policy-test)

# The sidebar update call-to-action is a presentation-only widget. Cover its
# visibility, progress, clickable pending download and retry states on Qt5/Qt6.
add_executable(sidebar-update-banner-test
    SidebarUpdateBannerTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/ui/SidebarUpdateBanner.cpp")
target_include_directories(sidebar-update-banner-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(sidebar-update-banner-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME sidebar-update-banner-test COMMAND sidebar-update-banner-test)
set_tests_properties(sidebar-update-banner-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(long-list-widget-test
    LongListWidgetTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/widgets/LongListWidget.cpp"
)

target_include_directories(long-list-widget-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(long-list-widget-test
    PRIVATE
        matterleast-models
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME long-list-widget-test COMMAND long-list-widget-test)
set_tests_properties(long-list-widget-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(long-list-widget-removal-test
    LongListWidgetRemovalTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/widgets/LongListWidget.cpp"
    "${CMAKE_SOURCE_DIR}/sources/widgets/LongListWidgetLayout.cpp"
)

target_include_directories(long-list-widget-removal-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(long-list-widget-removal-test
    PRIVATE
        matterleast-models
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME long-list-widget-removal-test COMMAND long-list-widget-removal-test)
set_tests_properties(long-list-widget-removal-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(overlay-scrollbar-manager-test
    OverlayScrollBarManagerTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/ui/OverlayScrollBarManager.cpp"
)

target_include_directories(overlay-scrollbar-manager-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(overlay-scrollbar-manager-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME overlay-scrollbar-manager-test COMMAND overlay-scrollbar-manager-test)
set_tests_properties(overlay-scrollbar-manager-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(post-source-request-gate-test
    PostSourceRequestGateTest.cpp
)

target_include_directories(post-source-request-gate-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-source-request-gate-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME post-source-request-gate-test COMMAND post-source-request-gate-test)

add_executable(post-source-decorator-chain-test
    PostSourceDecoratorChainTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/chat-area/AbstractPostSource.h"
)
target_include_directories(post-source-decorator-chain-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)
target_link_libraries(post-source-decorator-chain-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME post-source-decorator-chain-test COMMAND post-source-decorator-chain-test)

add_executable(message-formatter-test
    MessageFormatterTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/chat-area/post/MessageFormatter.cpp"
    "${CMAKE_SOURCE_DIR}/sources/chat-area/post/UserMentionLinkifier.cpp"
    "${CMAKE_SOURCE_DIR}/sources/graphics/NotificationMentionDetector.cpp"
)

target_include_directories(message-formatter-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(message-formatter-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME message-formatter-test COMMAND message-formatter-test)
set_tests_properties(message-formatter-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(user-mention-linkifier-test
    UserMentionLinkifierTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/chat-area/post/UserMentionLinkifier.cpp"
)

target_include_directories(user-mention-linkifier-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(user-mention-linkifier-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Gui
)

add_test(NAME user-mention-linkifier-test COMMAND user-mention-linkifier-test)
set_tests_properties(user-mention-linkifier-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# MessageContentWidget now reuses QuotedPostPreview, which in turn depends on
# production attachment and backend classes. Link the already compiled core
# instead of duplicating its sources and leaving out transitive definitions
# (including the Qt AUTOMOC-generated metaobjects).
add_executable(message-content-widget-test MessageContentWidgetTest.cpp)
target_include_directories(message-content-widget-test
    PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(message-content-widget-test PRIVATE
    matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME message-content-widget-test COMMAND message-content-widget-test)
set_tests_properties(message-content-widget-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(post-attachment-list-widget-test
    PostAttachmentListWidgetTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/chat-area/post/attachments/PostAttachmentListWidget.cpp"
    "${CMAKE_SOURCE_DIR}/sources/chat-area/post/attachments/AttachedBinaryFile.ui"
)
set_property(TARGET post-attachment-list-widget-test PROPERTY
    AUTOUIC_SEARCH_PATHS "${CMAKE_SOURCE_DIR}/sources/chat-area/post/attachments")

target_include_directories(post-attachment-list-widget-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-attachment-list-widget-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME post-attachment-list-widget-test COMMAND post-attachment-list-widget-test)
set_tests_properties(post-attachment-list-widget-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(channel-activity-tracker-test
    ChannelActivityTrackerTest.cpp
)

target_include_directories(channel-activity-tracker-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(channel-activity-tracker-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME channel-activity-tracker-test COMMAND channel-activity-tracker-test)
set_tests_properties(channel-activity-tracker-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(backend-user-test
    BackendUserTest.cpp
)

target_include_directories(backend-user-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(backend-user-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME backend-user-test COMMAND backend-user-test)

add_executable(backend-poll-test
    BackendPollTest.cpp
)

target_include_directories(backend-poll-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(backend-poll-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME backend-poll-test COMMAND backend-poll-test)

add_executable(sidebar-item-delegate-test
    SidebarItemDelegateTest.cpp
    "${CMAKE_SOURCE_DIR}/resource.qrc"
    "${CMAKE_SOURCE_DIR}/sources/channel-tree/ChannelItemDelegate.cpp"
    "${CMAKE_SOURCE_DIR}/sources/channel-tree/SidebarTreeView.cpp"
    "${CMAKE_SOURCE_DIR}/sources/channel-tree/SidebarTreeModel.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/IconUtils.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/TrayBadgePainter.cpp"
)

target_include_directories(sidebar-item-delegate-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(sidebar-item-delegate-test
    PRIVATE
        matterleast-core
        matterleast-qite
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
        Qt${QT_VERSION_MAJOR}::Svg
)

add_test(NAME sidebar-item-delegate-test COMMAND sidebar-item-delegate-test)
set_tests_properties(sidebar-item-delegate-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(post-window-selection-test
    PostWindowSelectionTest.cpp
)

target_include_directories(post-window-selection-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-window-selection-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME post-window-selection-test COMMAND post-window-selection-test)

add_executable(post-navigation-window-test
    PostNavigationWindowTest.cpp
)

target_include_directories(post-navigation-window-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-navigation-window-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME post-navigation-window-test COMMAND post-navigation-window-test)


add_executable(navigation-request-gate-test NavigationRequestGateTest.cpp)
target_include_directories(navigation-request-gate-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(navigation-request-gate-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME navigation-request-gate-test COMMAND navigation-request-gate-test)

# Canonical root-server URL must map to the same historical QtKeychain key.
add_executable(session-token-store-key-test
    SessionTokenStoreKeyTest.cpp
)
target_include_directories(session-token-store-key-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(session-token-store-key-test PRIVATE matterleast-core
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME session-token-store-key-test COMMAND session-token-store-key-test)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND MATTERLEAST_USE_KEYCHAIN)
    find_program(DBUS_RUN_SESSION dbus-run-session)
    if(DBUS_RUN_SESSION)
        add_test(NAME stalled-secret-service-test
            COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/stalled-secret-service.sh"
                $<TARGET_FILE:session-token-store-key-test> stalledSecretService)
        set_tests_properties(stalled-secret-service-test PROPERTIES TIMEOUT 12)
    endif()
endif()


add_executable(formatting-toolbar-overlay-test
    FormattingToolbarOverlayTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/chat-area/FormattingToolbarOverlay.cpp"
)
target_include_directories(formatting-toolbar-overlay-test
    PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(formatting-toolbar-overlay-test
    PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME formatting-toolbar-overlay-test COMMAND formatting-toolbar-overlay-test)
set_tests_properties(formatting-toolbar-overlay-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(composer-preview-markdown-test ComposerPreviewMarkdownTest.cpp)
target_include_directories(composer-preview-markdown-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(composer-preview-markdown-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME composer-preview-markdown-test COMMAND composer-preview-markdown-test)
set_tests_properties(composer-preview-markdown-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(message-text-edit-widget-test
    MessageTextEditWidgetTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/chat-area/outgoing-post/MessageTextEditWidget.cpp"
    "${CMAKE_SOURCE_DIR}/sources/widgets/InteractiveTextEdit.cpp"
)

target_include_directories(message-text-edit-widget-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(message-text-edit-widget-test
    PRIVATE
        matterleast-core
        matterleast-spellcheck
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME message-text-edit-widget-test COMMAND message-text-edit-widget-test)
set_tests_properties(message-text-edit-widget-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(quoted-reply-format-test
    QuotedReplyFormatTest.cpp
)

target_include_directories(quoted-reply-format-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(quoted-reply-format-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME quoted-reply-format-test COMMAND quoted-reply-format-test)

add_executable(post-cache-store-test
    PostCacheStoreTest.cpp
)

target_include_directories(post-cache-store-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-cache-store-test
    PRIVATE matterleast-core
        matterleast-crypto
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Sql
)

add_test(NAME post-cache-store-test COMMAND post-cache-store-test)

add_executable(post-cache-service-test
    PostCacheServiceTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/backend/PostCacheService.cpp"
    "${CMAKE_SOURCE_DIR}/sources/backend/PostCacheStore.cpp"
    "${CMAKE_SOURCE_DIR}/sources/backend/LocalMessageCrypto.cpp"
    "${CMAKE_SOURCE_DIR}/sources/backend/LocalContentKeyStore.cpp"
)

target_include_directories(post-cache-service-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-cache-service-test
    PRIVATE
        matterleast-settings
        matterleast-crypto
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Sql
)

add_test(NAME post-cache-service-test COMMAND post-cache-service-test)

add_executable(channel-gap-reconciliation-test
    ChannelGapReconciliationTest.cpp
)

target_include_directories(channel-gap-reconciliation-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(channel-gap-reconciliation-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME channel-gap-reconciliation-test COMMAND channel-gap-reconciliation-test)

add_executable(post-page-cursor-metadata-test
    PostPageCursorMetadataTest.cpp
)

target_include_directories(post-page-cursor-metadata-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(post-page-cursor-metadata-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME post-page-cursor-metadata-test COMMAND post-page-cursor-metadata-test)

# Test the application startup's default Qt log format without requiring the
# full GUI or replacing Qt's native platform message handler.
add_executable(logging-configuration-test
    LoggingConfigurationTest.cpp
)
target_include_directories(logging-configuration-test
    PRIVATE "${CMAKE_SOURCE_DIR}/sources"
)
target_link_libraries(logging-configuration-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME logging-configuration-test COMMAND logging-configuration-test)

add_executable(thread-navigation-placement-test
    ThreadNavigationPlacementTest.cpp
)

target_include_directories(thread-navigation-placement-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(thread-navigation-placement-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)

add_test(NAME thread-navigation-placement-test COMMAND thread-navigation-placement-test)

add_executable(thread-pane-layout-test
    ThreadPaneLayoutTest.cpp
)

target_include_directories(thread-pane-layout-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(thread-pane-layout-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME thread-pane-layout-test COMMAND thread-pane-layout-test)
set_tests_properties(thread-pane-layout-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(emoji-smooth-scaling-test EmojiSmoothScalingTest.cpp)
target_include_directories(emoji-smooth-scaling-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(emoji-smooth-scaling-test
    PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Gui)
add_test(NAME emoji-smooth-scaling-test COMMAND emoji-smooth-scaling-test)

add_executable(emoji-dialog-support-test
    EmojiDialogSupportTest.cpp
)

target_include_directories(emoji-dialog-support-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(emoji-dialog-support-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)

add_test(NAME emoji-dialog-support-test COMMAND emoji-dialog-support-test)
set_tests_properties(emoji-dialog-support-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(TARGET matterleast-widgets)
    add_executable(own-status-test OwnStatusTest.cpp)
    target_link_libraries(own-status-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME own-status-test COMMAND own-status-test)
    set_tests_properties(own-status-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(team-toolbar-test TeamToolbarTest.cpp
        "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(team-toolbar-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME team-toolbar-test COMMAND team-toolbar-test)
    set_tests_properties(team-toolbar-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # The GUI links resource.qrc separately from matterleast-widgets. This
    # integration test constructs the same menus/icons and must load their
    # embedded SVGs too, including on Windows where Qt SVG plugins are optional.
    add_executable(thread-tabs-integration-test
        ThreadTabsIntegrationTest.cpp
        "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(thread-tabs-integration-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_dependencies(thread-tabs-integration-test matterleast-translations)
    target_compile_definitions(thread-tabs-integration-test PRIVATE
        MATTERLEAST_TEST_RU_QM="${CMAKE_BINARY_DIR}/locale/ru/LC_MESSAGES/matterleast.qm")
    add_test(NAME thread-tabs-integration-test COMMAND thread-tabs-integration-test)
    set_tests_properties(thread-tabs-integration-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(backend-thread-summary-test BackendThreadSummaryTest.cpp)
    target_link_libraries(backend-thread-summary-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME backend-thread-summary-test COMMAND backend-thread-summary-test)
    set_tests_properties(backend-thread-summary-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")



    add_executable(thread-post-source-integration-test ThreadPostSourceIntegrationTest.cpp)
    target_link_libraries(thread-post-source-integration-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME thread-post-source-integration-test COMMAND thread-post-source-integration-test)
    set_tests_properties(thread-post-source-integration-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()


if(TARGET matterleast-widgets)

    add_executable(login-bootstrap-test LoginBootstrapTest.cpp)
    target_link_libraries(login-bootstrap-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME login-bootstrap-test COMMAND login-bootstrap-test)
    set_tests_properties(login-bootstrap-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(channel-post-source-live-sync-test ChannelPostSourceLiveSyncTest.cpp
        "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(channel-post-source-live-sync-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    if(WIN32)
        add_test(NAME channel-post-source-live-sync-test COMMAND channel-post-source-live-sync-test
            -o "${CMAKE_CURRENT_BINARY_DIR}/channel-post-source-live-sync-test.txt,txt")
    else()
        add_test(NAME channel-post-source-live-sync-test COMMAND channel-post-source-live-sync-test)
    endif()
    set_tests_properties(channel-post-source-live-sync-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()


add_executable(public-channel-paging-test PublicChannelPagingTest.cpp)
target_include_directories(public-channel-paging-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(public-channel-paging-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME public-channel-paging-test COMMAND public-channel-paging-test)

add_executable(avatar-image-test AvatarImageTest.cpp)
target_include_directories(avatar-image-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(avatar-image-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME avatar-image-test COMMAND avatar-image-test)
set_tests_properties(avatar-image-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(theme-icon-widgets-test
    ThemeIconWidgetsTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/ui/ThemeIconWidgets.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/BusyIndicator.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/IconUtils.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/TrayBadgePainter.cpp"
    "${CMAKE_SOURCE_DIR}/resource.qrc"
)
target_include_directories(theme-icon-widgets-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(theme-icon-widgets-test PRIVATE matterleast-settings Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Svg)
add_test(NAME theme-icon-widgets-test COMMAND theme-icon-widgets-test)
set_tests_properties(theme-icon-widgets-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(presence-avatar-label-test
    PresenceAvatarLabelTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/ui/PresenceAvatarLabel.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/BusyIndicator.cpp"
    "${CMAKE_SOURCE_DIR}/sources/ui/ClickableLabel.cpp"
)
target_include_directories(presence-avatar-label-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(presence-avatar-label-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME presence-avatar-label-test COMMAND presence-avatar-label-test)
set_tests_properties(presence-avatar-label-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(post-selection-policy-test PostSelectionPolicyTest.cpp)
target_include_directories(post-selection-policy-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(post-selection-policy-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME post-selection-policy-test COMMAND post-selection-policy-test)



add_executable(post-unread-request-test PostUnreadRequestTest.cpp)
target_include_directories(post-unread-request-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(post-unread-request-test PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME post-unread-request-test COMMAND post-unread-request-test)

# Aggregated tray attention must include hidden background account state.
if(TARGET matterleast-widgets)
    add_executable(account-tray-badge-model-test AccountTrayBadgeModelTest.cpp)
    target_link_libraries(account-tray-badge-model-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME account-tray-badge-model-test COMMAND account-tray-badge-model-test)
    set_tests_properties(account-tray-badge-model-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Servers sidebar shares AccountManager's QtCore tree and must edit layout
# atomically without resetting the unaffected view/account rows.
if(TARGET matterleast-widgets)
    add_executable(account-workspace-edit-test AccountWorkspaceEditTest.cpp)
    target_link_libraries(account-workspace-edit-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME account-workspace-edit-test COMMAND account-workspace-edit-test)
    set_tests_properties(account-workspace-edit-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# ChannelTree renders the shared incremental sidebar model. Account identity
# must survive in-place row reconciliation.
if(TARGET matterleast-widgets)
    add_executable(channel-tree-account-identity-test
        ChannelTreeAccountIdentityTest.cpp)
    target_link_libraries(channel-tree-account-identity-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME channel-tree-account-identity-test
        COMMAND channel-tree-account-identity-test)
    set_tests_properties(channel-tree-account-identity-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Authenticated Backend instances must keep login, preferences and
# cancellation isolated across simultaneous fake Mattermost servers.
if(TARGET matterleast-widgets)
    add_executable(backend-multi-server-login-test BackendMultiServerLoginTest.cpp)
    target_link_libraries(backend-multi-server-login-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Network)
    if(WIN32)
        # GUI-subsystem QtTest may not forward assertion output to CTest.
        # Capture the original invocation without changing its order or result.
        add_test(NAME backend-multi-server-login-test COMMAND backend-multi-server-login-test
            -o "${CMAKE_CURRENT_BINARY_DIR}/backend-multi-server-login-test.txt,txt")
    else()
        add_test(NAME backend-multi-server-login-test COMMAND backend-multi-server-login-test)
    endif()
    set_tests_properties(backend-multi-server-login-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(user-profile-recovery-test UserProfileRecoveryTest.cpp)
    target_link_libraries(user-profile-recovery-test
        PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME user-profile-recovery-test COMMAND user-profile-recovery-test)
    set_tests_properties(user-profile-recovery-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(quoted-post-preview-attachment-layout-test
        QuotedPostPreviewAttachmentLayoutTest.cpp)
    target_link_libraries(quoted-post-preview-attachment-layout-test
        PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME quoted-post-preview-attachment-layout-test
        COMMAND quoted-post-preview-attachment-layout-test)
    set_tests_properties(quoted-post-preview-attachment-layout-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(post-author-grouping-test PostAuthorGroupingTest.cpp "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(post-author-grouping-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME post-author-grouping-test COMMAND post-author-grouping-test)
    set_tests_properties(post-author-grouping-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(post-image-context-menu-test PostImageContextMenuTest.cpp)
    target_link_libraries(post-image-context-menu-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME post-image-context-menu-test COMMAND post-image-context-menu-test)
    set_tests_properties(post-image-context-menu-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(post-drag-selection-test PostDragSelectionTest.cpp)
    target_link_libraries(post-drag-selection-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    if(WIN32)
        add_test(NAME post-drag-selection-test COMMAND post-drag-selection-test
            -o "${CMAKE_CURRENT_BINARY_DIR}/post-drag-selection-test.txt,txt")
    else()
        add_test(NAME post-drag-selection-test COMMAND post-drag-selection-test)
    endif()
    set_tests_properties(post-drag-selection-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(post-reaction-interaction-test
        PostReactionInteractionTest.cpp "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(post-reaction-interaction-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    if(WIN32)
        add_test(NAME post-reaction-interaction-test COMMAND post-reaction-interaction-test
            -o "${CMAKE_CURRENT_BINARY_DIR}/post-reaction-interaction-test.txt,txt")
    else()
        add_test(NAME post-reaction-interaction-test COMMAND post-reaction-interaction-test)
    endif()
    set_tests_properties(post-reaction-interaction-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(emoji-picker-widget-test EmojiPickerWidgetTest.cpp)
    target_link_libraries(emoji-picker-widget-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME emoji-picker-widget-test COMMAND emoji-picker-widget-test)
    set_tests_properties(emoji-picker-widget-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    add_executable(manual-unread-read-state-test ManualUnreadReadStateTest.cpp)
    target_link_libraries(manual-unread-read-state-test PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME manual-unread-read-state-test COMMAND manual-unread-read-state-test)
    set_tests_properties(manual-unread-read-state-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    # Both presentation sites must use identical action definitions, icons
    # and dynamic Favorites state from one shared conversation menu builder.
    add_executable(conversation-actions-menu-test ConversationActionsMenuTest.cpp "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(conversation-actions-menu-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME conversation-actions-menu-test COMMAND conversation-actions-menu-test)
    set_tests_properties(conversation-actions-menu-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(MATTERLEAST_ENABLE_NATIVE_PLUGINS AND NOT MATTERLEAST_PLUGIN_VERIFY_KEY_FILE)
        target_compile_definitions(conversation-actions-menu-test PRIVATE MATTERLEAST_TEST_HEADER_MENU)
        set_tests_properties(conversation-actions-menu-test PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;MATTERLEAST_TEST_HEADER_MENU_PLUGIN_PATH=$<TARGET_FILE:matterleast-test-conversation-plugin>")
    endif()

    add_executable(channel-header-text-label-test ChannelHeaderTextLabelTest.cpp)
    target_link_libraries(channel-header-text-label-test
        PRIVATE
            matterleast-widgets
            Qt${QT_VERSION_MAJOR}::Test
    )
    add_test(NAME channel-header-text-label-test COMMAND channel-header-text-label-test)
    set_tests_properties(channel-header-text-label-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_executable(multiple-channels-viewed-event-test
    MultipleChannelsViewedEventTest.cpp
)
target_include_directories(multiple-channels-viewed-event-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)
target_link_libraries(multiple-channels-viewed-event-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME multiple-channels-viewed-event-test COMMAND multiple-channels-viewed-event-test)


if(TARGET matterleast-widgets)
    add_executable(file-preview-test FilePreviewTest.cpp)
    target_link_libraries(file-preview-test
        PRIVATE
            matterleast-widgets
            Qt${QT_VERSION_MAJOR}::Test
    )
    add_test(NAME file-preview-test COMMAND file-preview-test)
    set_tests_properties(file-preview-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_executable(attention-flash-lifetime-test AttentionFlashLifetimeTest.cpp)
target_include_directories(attention-flash-lifetime-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(attention-flash-lifetime-test
    PRIVATE Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME attention-flash-lifetime-test COMMAND attention-flash-lifetime-test)

add_executable(following-presentation-test FollowingPresentationTest.cpp)
target_include_directories(following-presentation-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(following-presentation-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME following-presentation-test COMMAND following-presentation-test)

add_executable(thin-splitter-test
    ThinSplitterTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/ui/ThinSplitter.cpp"
)
target_include_directories(thin-splitter-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(thin-splitter-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets
)
add_test(NAME thin-splitter-test COMMAND thin-splitter-test)
set_tests_properties(thin-splitter-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(TARGET matterleast-widgets)
    add_executable(user-search-dialog-test UserSearchDialogTest.cpp)
    target_link_libraries(user-search-dialog-test
        PRIVATE
            matterleast-widgets
            Qt${QT_VERSION_MAJOR}::Test
    )
    add_test(NAME user-search-dialog-test COMMAND user-search-dialog-test)
    set_tests_properties(user-search-dialog-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()


if(TARGET matterleast-widgets)
    add_executable(mention-autocomplete-test MentionAutocompleteTest.cpp)
    target_link_libraries(mention-autocomplete-test
        PRIVATE
            matterleast-widgets
            Qt${QT_VERSION_MAJOR}::Test
    )
    add_test(NAME mention-autocomplete-test COMMAND mention-autocomplete-test)
    set_tests_properties(mention-autocomplete-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_executable(user-group-editor-policy-test UserGroupEditorPolicyTest.cpp)
target_include_directories(user-group-editor-policy-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)
target_link_libraries(user-group-editor-policy-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME user-group-editor-policy-test COMMAND user-group-editor-policy-test)


add_executable(post-filter-policy-test PostFilterPolicyTest.cpp)
target_include_directories(post-filter-policy-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(post-filter-policy-test
    PRIVATE
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME post-filter-policy-test COMMAND post-filter-policy-test)

if(TARGET matterleast-widgets)
    add_executable(filtered-post-source-test FilteredPostSourceTest.cpp)
    target_link_libraries(filtered-post-source-test
        PRIVATE
            matterleast-widgets
            Qt${QT_VERSION_MAJOR}::Test
    )
    add_test(NAME filtered-post-source-test COMMAND filtered-post-source-test)
    set_tests_properties(filtered-post-source-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()


add_executable(draft-store-test
    DraftStoreTest.cpp
)
target_include_directories(draft-store-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(draft-store-test
    PRIVATE matterleast-core
        matterleast-crypto
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Core
)
add_test(NAME draft-store-test COMMAND draft-store-test)




add_executable(network-request-test
    NetworkRequestTest.cpp
)

target_include_directories(network-request-test
    PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
)

target_link_libraries(network-request-test
    PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Network
)

add_test(NAME network-request-test COMMAND network-request-test)

# A pair of account-bound HTTP transports must not exchange tokens or
# Set-Cookie state, even when connecting to the same Mattermost origin.
if(TARGET matterleast-widgets)
    add_executable(local-post-delete-tracker-test LocalPostDeleteTrackerTest.cpp)
    target_link_libraries(local-post-delete-tracker-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME local-post-delete-tracker-test COMMAND local-post-delete-tracker-test)
    set_tests_properties(local-post-delete-tracker-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

endif()

# Selecting search-only DM must not rebuild QTreeWidget during a selection update.
if(TARGET matterleast-widgets)
    add_executable(channel-tree-search-activation-test ChannelTreeSearchActivationTest.cpp)
    target_link_libraries(channel-tree-search-activation-test
        PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME channel-tree-search-activation-test
        COMMAND channel-tree-search-activation-test)
    set_tests_properties(channel-tree-search-activation-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# A context-menu click must never activate its sidebar row, while left-click
# navigation and the context-menu signal remain intact.
if(TARGET matterleast-widgets)
    add_executable(sidebar-right-click-test SidebarRightClickTest.cpp "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(sidebar-right-click-test
        PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    if(WIN32)
        add_test(NAME sidebar-right-click-test COMMAND sidebar-right-click-test
            -o "${CMAKE_CURRENT_BINARY_DIR}/sidebar-right-click-test.txt,txt")
    else()
        add_test(NAME sidebar-right-click-test COMMAND sidebar-right-click-test)
    endif()
    set_tests_properties(sidebar-right-click-test
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Corporate verification is exercised with an ephemeral keypair in CI.
if(MATTERLEAST_PLUGIN_VERIFY_KEY_FILE AND MATTERLEAST_PLUGIN_SIGNING_KEY_FILE)
    add_executable(trusted-plugin-load-test
        TrustedPluginLoadTest.cpp
)
    target_include_directories(trusted-plugin-load-test PRIVATE
        "${CMAKE_SOURCE_DIR}/sources"
        "${CMAKE_BINARY_DIR}/generated")
    target_compile_definitions(trusted-plugin-load-test PRIVATE
        MATTERLEAST_TRUSTED_PLUGINS_ONLY)
    target_link_libraries(trusted-plugin-load-test PRIVATE matterleast-core
        Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core matterleast-crypto)
    add_dependencies(trusted-plugin-load-test matterleast-seasonal-snow)
    add_test(NAME trusted-plugin-load-test COMMAND trusted-plugin-load-test)
    set_tests_properties(trusted-plugin-load-test PROPERTIES
        ENVIRONMENT "MATTERLEAST_SIGNED_PLUGIN_TEST_PATH=$<TARGET_FILE:matterleast-seasonal-snow>")
endif()

# Verifies authenticated envelopes and tamper rejection.
add_executable(local-message-crypto-test
    LocalMessageCryptoTest.cpp
)
target_include_directories(local-message-crypto-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(local-message-crypto-test PRIVATE matterleast-core matterleast-crypto Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME local-message-crypto-test COMMAND local-message-crypto-test)

# Isolated signature-policy tests use the same QCA target and static plugin
# import as production. In unsigned builds we verify fail-closed semantics.
add_executable(update-transfer-test UpdateTransferTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/update/UpdateTransfer.cpp")
target_include_directories(update-transfer-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(update-transfer-test PRIVATE Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME update-transfer-test COMMAND update-transfer-test)

add_executable(update-trust-policy-test
    UpdateTrustPolicyTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/update/UpdateTrustPolicy.cpp"
)
target_include_directories(update-trust-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources"
    "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(update-trust-policy-test PRIVATE matterleast-core
    matterleast-crypto Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME update-trust-policy-test COMMAND update-trust-policy-test)

# ZIP safety gates are platform-independent; validate the wire format on
# every CI runner, including Qt5. Extraction itself runs only on Windows.
add_executable(windows-zip-policy-test
    WindowsZipPolicyTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/update/WindowsZipInstaller.cpp")
target_include_directories(windows-zip-policy-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(windows-zip-policy-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME windows-zip-policy-test COMMAND windows-zip-policy-test)
if(WIN32)
    target_link_libraries(windows-zip-policy-test PRIVATE matterleast-miniz)
endif()

# The buildId of a packaged nightly must prevent downloading that same
# nightly while still allowing newer builds and channel transitions.
add_executable(windows-update-version-policy-test WindowsUpdateVersionPolicyTest.cpp)
target_include_directories(windows-update-version-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(windows-update-version-policy-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME windows-update-version-policy-test
    COMMAND windows-update-version-policy-test)

# Manual update checking must produce a result even if an installation cannot
# self-update (flat/Store/non-versioned layouts), rather than doing nothing.
if(WIN32 AND MATTERLEAST_ENABLE_UPDATE_CHECKS AND TARGET matterleast-widgets)
    add_executable(windows-update-feedback-test WindowsUpdateFeedbackTest.cpp)
    target_include_directories(windows-update-feedback-test PRIVATE
        "${CMAKE_SOURCE_DIR}/sources")
    target_link_libraries(windows-update-feedback-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME windows-update-feedback-test COMMAND windows-update-feedback-test)
endif()

# Spell-check source tokenization and Markdown exclusions on both Qt 5 and 6.
if(TARGET matterleast-widgets)
    add_executable(spellcheck-test SpellCheckTest.cpp)
    target_link_libraries(spellcheck-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME spellcheck-test COMMAND spellcheck-test)
    set_tests_properties(spellcheck-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The AI settings tab must disappear entirely in default (AI=OFF) builds.
# In opt-in builds the same test verifies that the tab is available.
if(TARGET matterleast-widgets)
    add_executable(ai-compile-time-gate-test AiCompileTimeGateTest.cpp)
    target_link_libraries(ai-compile-time-gate-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
    add_test(NAME ai-compile-time-gate-test COMMAND ai-compile-time-gate-test)
    set_tests_properties(ai-compile-time-gate-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Verify ACP JSON-RPC over a persistent stdio subprocess.
# Qt5/Qt6 share a fake agent; no external model or credentials are needed.
if(MATTERLEAST_ENABLE_AI AND TARGET matterleast-widgets)
    add_executable(acp-fake-agent AcpFakeAgent.cpp)
    target_link_libraries(acp-fake-agent PRIVATE Qt${QT_VERSION_MAJOR}::Core)

    add_executable(acp-client-test AcpClientTest.cpp)
    target_include_directories(acp-client-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
    target_compile_definitions(acp-client-test PRIVATE
        ACP_TEST_AGENT_PATH="$<TARGET_FILE:acp-fake-agent>")
    target_link_libraries(acp-client-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_dependencies(acp-client-test acp-fake-agent)
    add_test(NAME acp-client-test COMMAND acp-client-test)
    set_tests_properties(acp-client-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# MCP JSON-RPC stdio proxy is agent-independent: no GUI or account credentials.
if(TARGET matterleast-mcp-stdio)
    add_executable(mcp-stdio-bridge-test McpStdioBridgeTest.cpp)
    target_compile_definitions(mcp-stdio-bridge-test PRIVATE
        MATTERLEAST_MCP_BRIDGE_EXECUTABLE="$<TARGET_FILE:matterleast-mcp-stdio>")
    target_link_libraries(mcp-stdio-bridge-test PRIVATE
        Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Test)
    add_dependencies(mcp-stdio-bridge-test matterleast-mcp-stdio)
    add_test(NAME mcp-stdio-bridge-test COMMAND mcp-stdio-bridge-test)
endif()

# Retain the last useful docked-thread width even while its pane is hidden.
add_executable(thread-pane-width-test ThreadPaneWidthTest.cpp)
target_include_directories(thread-pane-width-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(thread-pane-width-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Widgets)
add_test(NAME thread-pane-width-test COMMAND thread-pane-width-test)
set_tests_properties(thread-pane-width-test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# A permissions error is JSON but not a channel. Never create a bogus DM or abort.

# Channel topics are Markdown channel headers. Verify header-only server
# mutations, forbidden users, and the editor's input/error behavior.
if(TARGET matterleast-widgets)
    add_executable(channel-topic-test ChannelTopicTest.cpp)
    target_link_libraries(channel-topic-test
        PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME channel-topic-test COMMAND channel-topic-test)
    set_tests_properties(channel-topic-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()


# The sidebar owns drag geometry instead of invoking QTreeWidget::dragMoveEvent.
# Keep continuous edge scrolling, wheel deltas and category probes covered.
add_executable(sidebar-drag-scroll-policy-test SidebarDragScrollPolicyTest.cpp)
target_include_directories(sidebar-drag-scroll-policy-test PRIVATE
    "${CMAKE_SOURCE_DIR}/sources")
target_link_libraries(sidebar-drag-scroll-policy-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Test Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME sidebar-drag-scroll-policy-test
    COMMAND sidebar-drag-scroll-policy-test)

if(TARGET matterleast-widgets)
    add_executable(channel-tree-drag-scroll-test ChannelTreeDragScrollTest.cpp)
    target_link_libraries(channel-tree-drag-scroll-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME channel-tree-drag-scroll-test COMMAND channel-tree-drag-scroll-test)
    set_tests_properties(channel-tree-drag-scroll-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Hidden membership system posts must not create runtime unread/mention state,
# even though they remain in the timeline's underlying post stream.
if(TARGET matterleast-widgets)
    add_executable(sidebar-hidden-membership-unread-test
        SidebarHiddenMembershipUnreadTest.cpp)
    target_link_libraries(sidebar-hidden-membership-unread-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME sidebar-hidden-membership-unread-test
        COMMAND sidebar-hidden-membership-unread-test)
    set_tests_properties(sidebar-hidden-membership-unread-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The Mattermost root message counter excludes membership system posts, but
# /posts pages include them. A full filtered tail must never hide older history.
if(TARGET matterleast-widgets)
    add_executable(channel-post-source-hidden-history-test
        ChannelPostSourceHiddenHistoryTest.cpp)
    target_link_libraries(channel-post-source-hidden-history-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME channel-post-source-hidden-history-test
        COMMAND channel-post-source-hidden-history-test)
    set_tests_properties(channel-post-source-hidden-history-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(TARGET matterleast-widgets)
    # Channel member integration tests also exercise chat-header QAction SVG
    # icons. The GUI resources are linked into the app, not matterleast-widgets.
    add_executable(channel-member-invite-test
        ChannelMemberInviteTest.cpp
        "${CMAKE_SOURCE_DIR}/sources/mobile/MobileUserPicker.cpp"
        "${CMAKE_SOURCE_DIR}/sources/mobile/MobileUserPicker.h"
        "${CMAKE_SOURCE_DIR}/sources/mobile/MobileDirectoryModel.cpp"
        "${CMAKE_SOURCE_DIR}/sources/mobile/MobileDirectoryModel.h"
        "${CMAKE_SOURCE_DIR}/resource.qrc")
    target_link_libraries(channel-member-invite-test PRIVATE
        matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    add_test(NAME channel-member-invite-test COMMAND channel-member-invite-test)
    set_tests_properties(channel-member-invite-test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The timed workloads remain manual. Compile their source in Linux test builds
# so a removed API breaks CI and the reachability audit sees these consumers.
if(TARGET matterleast-widgets AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(desktop-scenarios-compile OBJECT performance/DesktopScenarios.cpp)
    target_include_directories(desktop-scenarios-compile PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(desktop-scenarios-compile PRIVATE matterleast-widgets Qt${QT_VERSION_MAJOR}::Test)
    set_target_properties(desktop-scenarios-compile PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
endif()
