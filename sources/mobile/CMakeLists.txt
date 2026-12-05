# SPDX-License-Identifier: MIT
qt_add_executable(matterleast-mobile main.cpp MobileController.cpp MobileController.h
    MobileHistoryNavigation.cpp
    MobileTimelineModel.cpp MobileTimelineModel.h MobileCollectionModel.cpp MobileCollectionModel.h
    MobileDirectoryModel.cpp MobileDirectoryModel.h MobileUserPicker.cpp MobileUserPicker.h)
option(MATTERLEAST_QUICK_SMOKE_TEST "Include the host-only Quick smoke test" OFF)
if(MATTERLEAST_QUICK_SMOKE_TEST)
    if(ANDROID)
        message(FATAL_ERROR "Quick smoke testing requires a host build")
    endif()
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
        ../settings-form/FontCodec.h MobileMarkdown.h MobileMarkdown.cpp
        MobileImageLayout.h MobileImageLayout.cpp
        MobileAttachmentImage.h MobileAttachmentImage.cpp
        MobileFileSource.h MobileFileSource.cpp
    QML_FILES Main.qml DragRowPreview.qml SettingsPopup.qml ../settings-form/SettingsFormView.qml MessagePriorityPopup.qml UserGroupsPopup.qml MobileBackNavigation.qml BackLayer.qml BackComboBox.qml InteractiveDialogPopup.qml NewPollPopup.qml PollPopup.qml JoinTeamPopup.qml SidebarCategoryPopup.qml UserProfilePopup.qml MessageBubble.qml ReferencePreview.qml EmojiGlyph.qml MobileEmojiPicker.qml PostActionsPopup.qml AttachmentFilePopup.qml CollectionPage.qml DirectoryPopup.qml UserPickerPopup.qml ChannelDetailsPopup.qml QueuePage.qml QuickLongList.qml PasswordField.qml
        MobileTheme.qml MobileDraftPreview.qml ChatBackground.qml MessageImageGrid.qml MediaGallery.qml MediaTransportControls.qml CallPopup.qml
    RESOURCES icons/show-password.svg icons/hide-password.svg icons/chevron-right.svg icons/back.svg icons/close.svg icons/up.svg icons/down.svg icons/send.svg icons/check.svg artwork/chat-pattern.svg)
# Use the original desktop assets, not copies in the QML source directory.
set(_sidebar_icon_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../img")
qt_add_resources(matterleast-mobile "mobile_sidebar_icons"
    PREFIX "/sidebar-icons"
    BASE "${_sidebar_icon_dir}"
    FILES "${_sidebar_icon_dir}/bookmark.svg" "${_sidebar_icon_dir}/edit.svg"
          "${_sidebar_icon_dir}/heart-filled.svg" "${_sidebar_icon_dir}/burger_icon.svg"
          "${_sidebar_icon_dir}/add.svg" "${_sidebar_icon_dir}/menu-power.svg" "${_sidebar_icon_dir}/search.svg"
          "${_sidebar_icon_dir}/menu-settings.svg" "${_sidebar_icon_dir}/copy.svg"
          "${_sidebar_icon_dir}/bell.svg" "${_sidebar_icon_dir}/link.svg"
          "${_sidebar_icon_dir}/pin.svg" "${_sidebar_icon_dir}/unread.svg"
          "${_sidebar_icon_dir}/menu-folder.svg" "${_sidebar_icon_dir}/menu-logout.svg"
          "${_sidebar_icon_dir}/refresh.svg" "${_sidebar_icon_dir}/text-check.svg"
          "${_sidebar_icon_dir}/trash.svg"
          "${_sidebar_icon_dir}/paperclip.svg" "${_sidebar_icon_dir}/emoji.svg"
          "${_sidebar_icon_dir}/message-balloon.svg" "${_sidebar_icon_dir}/message-priority.svg"
          "${_sidebar_icon_dir}/voice-microphone.svg" "${_sidebar_icon_dir}/eye.svg"
          "${_sidebar_icon_dir}/call-start.svg" "${_sidebar_icon_dir}/call-end.svg"
          "${_sidebar_icon_dir}/format-bullet-list.svg" "${_sidebar_icon_dir}/format-numbered-list.svg")
target_link_libraries(matterleast-mobile PRIVATE
    matterleast-graphics matterleast-voice Qt6::Gui Qt6::Svg Qt6::Qml Qt6::Quick Qt6::Multimedia)
target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_VOICE_RECORDING)
set_target_properties(matterleast-mobile PROPERTIES
    AUTOUIC OFF
    QT_ANDROID_MIN_SDK_VERSION 28
    QT_ANDROID_APP_NAME "MatterLeast"
    QT_ANDROID_APP_ICON "@mipmap/matterleast"
    QT_ANDROID_PACKAGE_NAME "io.github.ri0n.matterleast")

if(ANDROID)
    qt_add_resources(matterleast-mobile "mobile_call_sounds"
        PREFIX "/sounds" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/incoming-call.wav")
    target_sources(matterleast-mobile PRIVATE AndroidNotifications.cpp AndroidNotifications.h
        AndroidDownloadFolder.cpp AndroidDownloadFolder.h
        AndroidCallsMedia.cpp AndroidCallsMedia.h MobileCalls.cpp MobileCalls.h
        ../calls/CallsSession.cpp ../calls/CallsSession.h)
    option(MATTERLEAST_ANDROID_RTC_PROBE "Expose the experimental Android WebView RTC diagnostic" ON)
    if(MATTERLEAST_ANDROID_RTC_PROBE)
        target_sources(matterleast-mobile PRIVATE AndroidRtcProbe.h)
        target_compile_definitions(matterleast-mobile PRIVATE MATTERLEAST_ANDROID_RTC_PROBE)
        qt_add_android_permission(matterleast-mobile NAME android.permission.CAMERA)
    endif()
    # QCA uses native Android cryptography. Qt Network still needs TLS libraries.
    set(MATTERLEAST_ANDROID_OPENSSL_DIR "" CACHE PATH "Pinned android_openssl checkout")
    set(_tls_abi "${CMAKE_ANDROID_ARCH_ABI}")
    if(NOT _tls_abi)
        set(_tls_abi "${ANDROID_ABI}")
    endif()
    set(_tls_dir "${MATTERLEAST_ANDROID_OPENSSL_DIR}/ssl_3/${_tls_abi}")
    if(NOT EXISTS "${_tls_dir}/libssl_3.so" OR NOT EXISTS "${_tls_dir}/libcrypto_3.so")
        message(FATAL_ERROR "Provide the locked Android OpenSSL checkout for Qt TLS")
    endif()
    set_property(TARGET matterleast-mobile APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
        "${_tls_dir}/libcrypto_3.so" "${_tls_dir}/libssl_3.so")
    set_property(TARGET matterleast-mobile PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/android")
    qt_add_android_permission(matterleast-mobile NAME android.permission.INTERNET)
    qt_add_android_permission(matterleast-mobile NAME android.permission.RECORD_AUDIO)
    qt_add_android_permission(matterleast-mobile NAME android.permission.MODIFY_AUDIO_SETTINGS)
    qt_add_android_permission(matterleast-mobile NAME android.permission.POST_NOTIFICATIONS)
endif()
