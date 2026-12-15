# SPDX-License-Identifier: MIT

target_sources(matterleast-core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/AccountNotifications.cpp")

if(TARGET matterleast-widgets)
    target_sources(matterleast-widgets PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/NotificationManager.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/NotificationRingtone.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/SoundThemeFiles.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/SoundThemeAudio.cpp")
endif()
