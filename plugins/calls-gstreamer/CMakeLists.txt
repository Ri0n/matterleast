include("${CMAKE_SOURCE_DIR}/cmake/MatterLeastPluginSigning.cmake")

find_package(PkgConfig REQUIRED)
pkg_check_modules(MATTERLEAST_GST REQUIRED IMPORTED_TARGET
    gstreamer-1.0>=1.24
    gstreamer-webrtc-1.0>=1.24
    gstreamer-sdp-1.0>=1.24
    gstreamer-rtp-1.0>=1.24
    gstreamer-video-1.0>=1.24
    gstreamer-app-1.0>=1.24
    glib-2.0
)

# Reuse only the capture subsystem, not PsiMedia's RTP/Jingle provider.
# The source checkout can be supplied by an offline distro build.
include(FetchContent)
FetchContent_Declare(matterleast_screen_capture
    GIT_REPOSITORY https://github.com/psi-im/psimedia.git
    GIT_TAG fad80bdc262061c33fa93756a084adfcd18f275f
    GIT_SUBMODULES ""
    SOURCE_SUBDIR gstprovider/screen-capture-only)
if(CMAKE_VERSION VERSION_LESS 3.18)
    FetchContent_GetProperties(matterleast_screen_capture)
    if(NOT matterleast_screen_capture_POPULATED)
        FetchContent_Populate(matterleast_screen_capture)
    endif()
else()
    FetchContent_MakeAvailable(matterleast_screen_capture)
endif()
set(_capture_dir "${matterleast_screen_capture_SOURCE_DIR}/gstprovider")
add_library(matterleast-calls-gstreamer MODULE
    CallsPlugin.cpp
    "${CMAKE_SOURCE_DIR}/sources/calls/CallsSession.cpp"
    "${CMAKE_SOURCE_DIR}/sources/calls/CallsSession.h"
    CallsWindow.cpp
    ScreenSharePicker.cpp
    ScreenSharePicker.h
    GstAudioEngine.cpp
    "${_capture_dir}/gstscreencapturecontext.cpp"
    "${_capture_dir}/gstscreencapturecontext.h"
    "${_capture_dir}/screencapturedevice.cpp"
    "${_capture_dir}/screencapture_native_x11.cpp"
    "${CMAKE_SOURCE_DIR}/sources/calls/CallsMediaMap.cpp"
)
target_link_libraries(matterleast-calls-gstreamer PRIVATE
    matterleast-plugin-api
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Widgets
    PkgConfig::MATTERLEAST_GST
)
target_include_directories(matterleast-calls-gstreamer PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${matterleast_screen_capture_SOURCE_DIR}"
    "${matterleast_screen_capture_SOURCE_DIR}/psimedia"
    "${_capture_dir}"
)
find_package(X11 QUIET)
if(X11_FOUND)
    target_compile_definitions(matterleast-calls-gstreamer PRIVATE PSIMEDIA_SCREEN_X11)
    target_include_directories(matterleast-calls-gstreamer PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(matterleast-calls-gstreamer PRIVATE ${X11_LIBRARIES})
    if(X11_Xrandr_LIB AND X11_Xrandr_INCLUDE_PATH)
        target_compile_definitions(matterleast-calls-gstreamer PRIVATE PSIMEDIA_SCREEN_XRANDR)
        target_include_directories(matterleast-calls-gstreamer PRIVATE ${X11_Xrandr_INCLUDE_PATH})
        target_link_libraries(matterleast-calls-gstreamer PRIVATE ${X11_Xrandr_LIB})
    endif()
endif()
find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS DBus)
if(TARGET Qt${QT_VERSION_MAJOR}::DBus)
    target_sources(matterleast-calls-gstreamer PRIVATE "${_capture_dir}/screencapture_portal.cpp")
    target_compile_definitions(matterleast-calls-gstreamer PRIVATE PSIMEDIA_SCREEN_PORTAL)
    target_link_libraries(matterleast-calls-gstreamer PRIVATE Qt${QT_VERSION_MAJOR}::DBus)
endif()
target_compile_definitions(matterleast-calls-gstreamer PRIVATE
    GST_USE_UNSTABLE_API
)
set_target_properties(matterleast-calls-gstreamer PROPERTIES
    CXX_STANDARD 17
)
if(CMAKE_CONFIGURATION_TYPES)
    set(_calls_output_dir "${CMAKE_BINARY_DIR}/$<CONFIG>/plugins")
else()
    set(_calls_output_dir "${CMAKE_BINARY_DIR}/plugins")
endif()
set_target_properties(matterleast-calls-gstreamer PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${_calls_output_dir}"
    RUNTIME_OUTPUT_DIRECTORY "${_calls_output_dir}"
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_target_properties(matterleast-calls-gstreamer PROPERTIES
        PREFIX ""
        OUTPUT_NAME "calls-gstreamer")
endif()

matterleast_sign_plugin(matterleast-calls-gstreamer
    DESTINATION "${MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR}"
    COMPONENT Calls)

install(TARGETS matterleast-calls-gstreamer
    LIBRARY DESTINATION "${MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR}"
            COMPONENT Calls
    RUNTIME DESTINATION "${MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR}"
            COMPONENT Calls
)
