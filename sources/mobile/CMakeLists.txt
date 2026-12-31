# SPDX-License-Identifier: MIT
set(_apk_updates OFF)
if(ANDROID)
    qt_policy(SET QTP0002 NEW)
    set(_tls_abi "${CMAKE_ANDROID_ARCH_ABI}")
    if(NOT _tls_abi)
        set(_tls_abi "${ANDROID_ABI}")
    endif()
    set(MATTERLEAST_FCM_CONFIG "" CACHE FILEPATH "Operator-supplied Firebase Android resources XML (empty disables FCM)")
    if(MATTERLEAST_ENABLE_UPDATE_CHECKS AND NOT MATTERLEAST_FCM_CONFIG AND _tls_abi STREQUAL "arm64-v8a")
        set(_apk_updates ON)
    endif()
endif()
if(_apk_updates)
    set(_apk_update_qml UpdatePopup.qml)
endif()

qt_add_executable(matterleast-mobile main.cpp MobileController.cpp MobileController.h
    MobileHistoryNavigation.cpp
    MobileDirectoryModel.cpp MobileDirectoryModel.h MobileUserPicker.cpp MobileUserPicker.h)
matterleast_configure_translations(matterleast-mobile)
option(MATTERLEAST_QUICK_SMOKE_TEST "Include the host-only Quick smoke test" OFF)
if(MATTERLEAST_QUICK_SMOKE_TEST)
    if(ANDROID OR IOS)
        message(FATAL_ERROR "Quick smoke testing requires a host build")
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    target_link_libraries(matterleast-mobile PRIVATE Qt6::Test)
    target_sources(matterleast-mobile PRIVATE ../../tests/QuickSmokeTest.cpp)
    target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_QUICK_SMOKE_TEST)
endif()
set_source_files_properties(MobileTheme.qml MobileBackNavigation.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(../settings-form/SettingsFormView.qml PROPERTIES QT_RESOURCE_ALIAS SettingsFormView.qml)
qt_add_qml_module(matterleast-mobile
    URI MatterLeast.Mobile
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    SOURCES
        ../settings-form/FontCodec.h MobileMarkdown.h MobileMarkdown.cpp MobileUnicodeEmoji.h
        MobileImageLayout.h MobileImageLayout.cpp MobileAppearance.h
        MobileAttachmentImage.h MobileAttachmentImage.cpp
        MobileAnimatedEmoji.h MobileAnimatedEmoji.cpp
        MobileVideoFrameSource.h
        MobileFileSource.h MobileFileSource.cpp
    QML_FILES Main.qml ChannelBookmarkDialog.qml BookmarkPagePopup.qml ${_apk_update_qml} WorkspaceLayoutPage.qml DragRowPreview.qml SettingsPopup.qml ../settings-form/SettingsFormView.qml MessagePriorityPopup.qml PostTimePanel.qml UserGroupsPopup.qml MobileBackNavigation.qml BackLayer.qml BackComboBox.qml InteractiveDialogPopup.qml NewPollPopup.qml PollPopup.qml JoinTeamPopup.qml SidebarCategoryPopup.qml UserProfilePopup.qml MessageBubble.qml MessageMarkdownBody.qml InlineTextSelection.qml MessageInsetCard.qml HorizontalSwipeHandler.qml AnimatedRichText.qml ReferencePreview.qml EmojiGlyph.qml CustomStatusEmoji.qml MobileEmojiPicker.qml PostActionsPopup.qml AttachmentFilePopup.qml CollectionPage.qml DirectoryPopup.qml DirectoryPopupBase.qml DirectoryTitle.qml DirectoryAvatar.qml DirectoryInlineAction.qml UserPickerPopup.qml ChannelDetailsPage.qml ChannelCreationPage.qml OwnStatusPopup.qml QueuePage.qml ScrollableToolbar.qml MobileScrollView.qml QuickLongList.qml PasswordField.qml
        MobileTheme.qml MobileDraftPreview.qml VoiceRecordGesture.qml ChatBackground.qml MessageImageGrid.qml MediaGallery.qml MediaTransportControls.qml InlineAudioPlayer.qml CallPopup.qml CallControls.qml MobileCallVideo.qml
    RESOURCES icons/clock.svg icons/show-password.svg icons/hide-password.svg icons/chevron-right.svg icons/back.svg icons/close.svg icons/up.svg icons/down.svg icons/send.svg icons/check.svg icons/call-video.svg icons/call-audio.svg icons/call-screen.svg icons/media-play.svg icons/media-pause.svg icons/media-download.svg icons/reply.svg icons/forward.svg artwork/chat-pattern.svg)
# Use the original desktop assets, not copies in the QML source directory.
set(_sidebar_icon_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../img")
qt_add_resources(matterleast-mobile "mobile_sidebar_icons"
    PREFIX "/sidebar-icons"
    BASE "${_sidebar_icon_dir}"
    FILES "${_sidebar_icon_dir}/bookmark.svg" "${_sidebar_icon_dir}/edit.svg"
          "${_sidebar_icon_dir}/heart-filled.svg" "${_sidebar_icon_dir}/burger_icon.svg"
          "${_sidebar_icon_dir}/add.svg" "${_sidebar_icon_dir}/menu-power.svg" "${_sidebar_icon_dir}/search.svg"
          "${_sidebar_icon_dir}/menu-settings.svg" "${_sidebar_icon_dir}/copy.svg"
          "${_sidebar_icon_dir}/bell.svg" "${_sidebar_icon_dir}/bell-filled.svg" "${_sidebar_icon_dir}/link.svg"
          "${_sidebar_icon_dir}/pin.svg" "${_sidebar_icon_dir}/unread.svg"
          "${_sidebar_icon_dir}/menu-folder.svg" "${_sidebar_icon_dir}/menu-logout.svg"
          "${_sidebar_icon_dir}/refresh.svg" "${_sidebar_icon_dir}/text-check.svg"
          "${_sidebar_icon_dir}/receipt-sent.svg" "${_sidebar_icon_dir}/receipt-read.svg"
          "${_sidebar_icon_dir}/mark-all-read.svg"
          "${_sidebar_icon_dir}/trash.svg"
          "${_sidebar_icon_dir}/paperclip.svg" "${_sidebar_icon_dir}/emoji.svg"
          "${_sidebar_icon_dir}/message-balloon.svg" "${_sidebar_icon_dir}/message-priority.svg"
          "${_sidebar_icon_dir}/menu-poll.svg" "${_sidebar_icon_dir}/menu-info.svg" "${_sidebar_icon_dir}/members.svg"
          "${_sidebar_icon_dir}/voice-microphone.svg" "${_sidebar_icon_dir}/eye.svg"
          "${_sidebar_icon_dir}/call-start.svg" "${_sidebar_icon_dir}/call-end.svg"
          "${_sidebar_icon_dir}/format-bullet-list.svg" "${_sidebar_icon_dir}/format-numbered-list.svg")
# The shared registry also knows the image-backed built-in emoji. Keep its
# resource path identical to the Widgets application without shipping all
# unrelated desktop resources.
qt_add_resources(matterleast-mobile "mobile_builtin_emoji"
    PREFIX "/img"
    BASE "${_sidebar_icon_dir}"
    FILES "${_sidebar_icon_dir}/mattermost-emoji.png")
target_link_libraries(matterleast-mobile PRIVATE
    matterleast-graphics matterleast-voice matterleast-qite Qt6::Gui Qt6::Svg Qt6::Qml Qt6::Quick Qt6::Multimedia)
target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_VOICE_RECORDING)
set_target_properties(matterleast-mobile PROPERTIES AUTOUIC OFF)
if(IOS)
    include(ios/Bundle.cmake)
    return()
endif()
# Keep test APKs interchangeable within a release, even across branch counters.
# Preserve the existing major/minor scale for upgrades from published APKs.
if(PROJECT_VERSION_MINOR GREATER 999)
    message(FATAL_ERROR "Android minor version must be below 1000")
endif()
math(EXPR _android_version_code "${PROJECT_VERSION_MAJOR} * 1000000 + ${PROJECT_VERSION_MINOR} * 1000")
# Keep a positive versionCode for explicit 0.0.0 test builds.
if(_android_version_code EQUAL 0)
    set(_android_version_code 1)
endif()
if(_android_version_code GREATER 2100000000)
    message(FATAL_ERROR "Android versionCode exceeds the store limit")
endif()
set_target_properties(matterleast-mobile PROPERTIES
    QT_ANDROID_VERSION_CODE "${_android_version_code}"
    QT_ANDROID_MIN_SDK_VERSION 28
    QT_ANDROID_APP_NAME "MatterLeast"
    QT_ANDROID_APP_ICON "@mipmap/matterleast"
    QT_ANDROID_PACKAGE_NAME "io.github.ri0n.matterleast"
    QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}")

if(ANDROID)
    # Do not depend on Gradle finding its strip tool to remove DWARF from the
    # linked application (including objects from bundled static libraries).
    # Debug and RelWithDebInfo retain their normal debugging information.
    target_link_options(matterleast-mobile PRIVATE "$<$<CONFIG:Release>:LINKER:--strip-debug>")
    qt_add_resources(matterleast-mobile "mobile_call_sounds"
        PREFIX "/sounds" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/incoming-call.wav")
    target_sources(matterleast-mobile PRIVATE AndroidNotifications.cpp AndroidNotifications.h
        AndroidDownloadFolder.cpp AndroidDownloadFolder.h AndroidSystemBars.cpp AndroidSystemBars.h
        AndroidCallsMedia.cpp AndroidCallsMedia.h MobileCalls.cpp MobileCalls.h
        ../calls/CallsSession.cpp ../calls/CallsSession.h
        ../calls/CallsMediaMap.cpp)
    option(MATTERLEAST_ANDROID_RTC_PROBE "Expose the experimental Android WebView RTC diagnostic" ON)
    if(MATTERLEAST_ANDROID_RTC_PROBE)
        target_sources(matterleast-mobile PRIVATE AndroidRtcProbe.h)
        target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_ANDROID_RTC_PROBE)
    endif()
    # Only the application DSO exports main and JNI entry points. Qt plugins
    # remain separate in the stock Android SDK.
    set(_exports "${CMAKE_CURRENT_SOURCE_DIR}/android.map")
    set_property(TARGET matterleast-mobile APPEND PROPERTY LINK_DEPENDS "${_exports}")
    target_link_options(matterleast-mobile PRIVATE
        "$<$<CONFIG:Release>:-Wl,--version-script=${_exports},--gc-sections,--icf=safe,--as-needed>"
        "$<$<CONFIG:Release>:-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/matterleast.map>")
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set_property(TARGET matterleast-mobile PROPERTY QT_ANDROID_LEGACY_PACKAGING TRUE)
    endif()
    # QCA uses native Android cryptography. Qt Network still needs TLS libraries.
    set(MATTERLEAST_ANDROID_OPENSSL_DIR "" CACHE PATH "Override the Android OpenSSL bundle root")
    set(_tls_bundle "${MATTERLEAST_ANDROID_OPENSSL_DIR}")
    if(NOT _tls_bundle)
        # Qt Creator installs this bundle under the Android SDK.
        foreach(_sdk_root IN ITEMS "${ANDROID_SDK_ROOT}" "$ENV{ANDROID_HOME}" "$ENV{ANDROID_SDK_ROOT}")
            set(_sdk_tls "${_sdk_root}/android_openssl/ssl_3/${_tls_abi}")
            if(_sdk_root AND EXISTS "${_sdk_tls}/libssl_3.so" AND EXISTS "${_sdk_tls}/libcrypto_3.so")
                set(_tls_bundle "${_sdk_root}/android_openssl")
                break()
            endif()
        endforeach()
    endif()
    if(NOT _tls_bundle)
        include(FetchContent)
        matterleast_load_dependency(android_openssl MATTERLEAST_ANDROID_OPENSSL_LOCK COMMIT_ONLY)
        FetchContent_Declare(matterleast_android_openssl
            URL https://codeload.github.com/KDAB/android_openssl/tar.gz/${MATTERLEAST_ANDROID_OPENSSL_LOCK_COMMIT}
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            # This bundle supplies runtime files only.
            SOURCE_SUBDIR ssl_3/${_tls_abi})
        FetchContent_MakeAvailable(matterleast_android_openssl)
        set(_tls_bundle "${matterleast_android_openssl_SOURCE_DIR}")
    endif()
    set(_tls_dir "${_tls_bundle}/ssl_3/${_tls_abi}")
    if(NOT EXISTS "${_tls_dir}/libssl_3.so" OR NOT EXISTS "${_tls_dir}/libcrypto_3.so")
        message(FATAL_ERROR "Android OpenSSL runtime for ${_tls_abi} was not found in ${_tls_dir}. "
            "Set MATTERLEAST_ANDROID_OPENSSL_DIR to a bundle containing both libssl_3.so and libcrypto_3.so.")
    endif()
    message(STATUS "MatterLeast Android OpenSSL: ${_tls_dir}")
    set_property(TARGET matterleast-mobile APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
        "${_tls_dir}/libcrypto_3.so" "${_tls_dir}/libssl_3.so")
    # Optional Firebase package overlay; preserve the installed Qt Gradle
    # template instead of maintaining a second Qt build system.
    set(MATTERLEAST_FCM_GRADLE_TEMPLATE "" CACHE FILEPATH "Installed Qt Android build.gradle template")
    set(_android_package "${CMAKE_CURRENT_SOURCE_DIR}/android")
    set(_installer_java "src/io/github/ri0n/matterleast/ApkInstaller.java")
    if(MATTERLEAST_FCM_CONFIG OR _apk_updates)
        if(MATTERLEAST_FCM_CONFIG)
            set(_android_package "${CMAKE_CURRENT_BINARY_DIR}/android-fcm-package")
            file(REMOVE "${_android_package}/${_installer_java}")
        else()
            set(_android_package "${CMAKE_CURRENT_BINARY_DIR}/android-updater-package")
        endif()
        file(GLOB_RECURSE _package_files CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/android"
            "${CMAKE_CURRENT_SOURCE_DIR}/android/*")
        foreach(_file IN LISTS _package_files)
            configure_file("${CMAKE_CURRENT_SOURCE_DIR}/android/${_file}" "${_android_package}/${_file}" COPYONLY)
        endforeach()
    endif()
    if(MATTERLEAST_FCM_CONFIG)
        if(NOT MATTERLEAST_USE_KEYCHAIN)
            message(FATAL_ERROR "FCM requires saved authenticated sessions in QtKeychain")
        endif()
        if(NOT EXISTS "${MATTERLEAST_FCM_CONFIG}" OR NOT EXISTS "${MATTERLEAST_FCM_GRADLE_TEMPLATE}")
            message(FATAL_ERROR "FCM requires a resources XML file and the installed Qt Android build.gradle template")
        endif()
        set(_fcm_java "src/io/github/ri0n/matterleast/FcmPushService.java")
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/android-fcm/${_fcm_java}" "${_android_package}/${_fcm_java}" COPYONLY)
        set(_cold_java "src/io/github/ri0n/matterleast/ColdCallVerifierService.java")
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/android-fcm/${_cold_java}" "${_android_package}/${_cold_java}" COPYONLY)
        configure_file("${MATTERLEAST_FCM_CONFIG}" "${_android_package}/res/values/matterleast_fcm.xml" COPYONLY)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MATTERLEAST_FCM_GRADLE_TEMPLATE}")
        file(READ "${MATTERLEAST_FCM_GRADLE_TEMPLATE}" _gradle)
        file(WRITE "${_android_package}/build.gradle" "${_gradle}\n dependencies { implementation 'com.google.firebase:firebase-messaging:25.0.1' }\n")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/android/AndroidManifest.xml" _manifest)
        string(REPLACE "</application>" "
        <meta-data android:name=\"firebase_messaging_auto_init_enabled\" android:value=\"false\" />
        <meta-data android:name=\"firebase_analytics_collection_enabled\" android:value=\"false\" />
        <service android:name=\"io.github.ri0n.matterleast.FcmPushService\" android:exported=\"false\">
            <intent-filter><action android:name=\"com.google.firebase.MESSAGING_EVENT\" /></intent-filter>
        </service>
        <service android:name=\"io.github.ri0n.matterleast.ColdCallVerifierService\"
                 android:exported=\"false\" android:process=\":call_verifier\"
                 android:foregroundServiceType=\"shortService\">
            <meta-data android:name=\"android.app.lib_name\" android:value=\"-- %%INSERT_APP_LIB_NAME%% --\" />
            <meta-data android:name=\"android.app.arguments\" android:value=\"--cold-call-verifier\" />
            <meta-data android:name=\"android.app.background_running\" android:value=\"true\" />
        </service>
        <receiver android:name=\"io.github.ri0n.matterleast.FcmPushService$VerifiedCallReceiver\" android:exported=\"false\" />
    </application>" _manifest "${_manifest}")
        file(WRITE "${_android_package}/AndroidManifest.xml" "${_manifest}")
        # QAndroidService in AndroidColdCallVerifier.cpp is a private Qt API.
        # Keep this dependency scoped to FCM builds and the bundled Qt version.
        find_package(Qt6 REQUIRED COMPONENTS CorePrivate)
        target_link_libraries(matterleast-mobile PRIVATE Qt6::CorePrivate)
        target_sources(matterleast-mobile PRIVATE AndroidPush.h AndroidColdCallVerifier.cpp AndroidColdCallVerifier.h)
        target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_ANDROID_FCM)
    endif()
    # Include the installer bytecode and receiver only in opt-in APK updater builds.
    if(_apk_updates)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/android-updater/${_installer_java}"
            "${_android_package}/${_installer_java}" COPYONLY)
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/android/AndroidManifest.xml" _manifest)
        string(REPLACE "</application>" "
        <receiver android:name=\"io.github.ri0n.matterleast.ApkInstaller\" android:exported=\"false\" />
    </application>" _manifest "${_manifest}")
        file(WRITE "${_android_package}/AndroidManifest.xml" "${_manifest}")
        set(MATTERLEAST_ANDROID_INSTALL_ID "" CACHE STRING "Immutable Android build identity")
        if(MATTERLEAST_ANDROID_INSTALL_ID AND NOT MATTERLEAST_ANDROID_INSTALL_ID MATCHES "^[a-zA-Z0-9.-]+$")
            message(FATAL_ERROR "Invalid Android install identity")
        endif()
        target_sources(matterleast-mobile PRIVATE AndroidUpdates.cpp AndroidUpdates.h
            ../update/UpdateTransfer.cpp ../update/UpdateTrustPolicy.cpp)
        target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_APK_UPDATES
            MATTERLEAST_ANDROID_INSTALL_ID="${MATTERLEAST_ANDROID_INSTALL_ID}")
        qt_add_android_permission(matterleast-mobile NAME android.permission.REQUEST_INSTALL_PACKAGES)
        qt_add_android_permission(matterleast-mobile NAME android.permission.ACCESS_NETWORK_STATE)
    endif()
    set_property(TARGET matterleast-mobile PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR "${_android_package}")
    qt_add_android_permission(matterleast-mobile NAME android.permission.INTERNET)
    qt_add_android_permission(matterleast-mobile NAME android.permission.RECORD_AUDIO)
    qt_add_android_permission(matterleast-mobile NAME android.permission.CAMERA)
    qt_add_android_permission(matterleast-mobile NAME android.permission.MODIFY_AUDIO_SETTINGS)
    qt_add_android_permission(matterleast-mobile NAME android.permission.POST_NOTIFICATIONS)
endif()
