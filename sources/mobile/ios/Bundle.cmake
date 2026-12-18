# SPDX-License-Identifier: MIT
# UILaunchScreen is declared in the plist. Linux has no storyboard compiler.
set(QT_NO_SET_DEFAULT_IOS_LAUNCH_SCREEN ON)
set_target_properties(matterleast-mobile PROPERTIES
    OUTPUT_NAME MatterLeast
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_GUI_IDENTIFIER io.github.ri0n.matterleast
    MACOSX_BUNDLE_BUNDLE_NAME MatterLeast
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_LIST_DIR}/Info.plist.in")
target_link_libraries(matterleast-mobile PRIVATE Qt6::QuickControls2)
# QML import scanning handles the declarative plugins. SQL and TLS are
# selected at runtime, so keep their static registrations in the executable.
qt_import_plugins(matterleast-mobile INCLUDE
    Qt6::QIOSIntegrationPlugin Qt6::QSQLiteDriverPlugin Qt6::QSecureTransportBackendPlugin
    Qt6::QDarwinMicrophonePermissionPlugin Qt6::QSvgPlugin
    Qt6::QDarwinMediaPlugin
    EXCLUDE Qt6::QFFmpegMediaPlugin)

if(MATTERLEAST_IOS_INTEGRATION)
    if(NOT CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        message(FATAL_ERROR "The iOS integration check requires a simulator SDK")
    endif()
    target_sources(matterleast-mobile PRIVATE "${PROJECT_SOURCE_DIR}/tests/IosIntegration.cpp")
    target_link_libraries(matterleast-mobile PRIVATE Qt6::Sql Qt6::Network)
endif()
