include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/MatterLeastPluginSigning.cmake")

set(MATTERLEAST_PLUGIN_API_VERSION "1.4.0")

add_library(matterleast-plugin-api INTERFACE)
add_library(MatterLeast::PluginApi ALIAS matterleast-plugin-api)

set_target_properties(matterleast-plugin-api PROPERTIES
    EXPORT_NAME PluginApi
)

target_include_directories(matterleast-plugin-api
    INTERFACE
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_link_libraries(matterleast-plugin-api
    INTERFACE
        Qt${QT_VERSION_MAJOR}::Core
)

# The headless runtime uses the same semantic plugin API, but neither builds
# nor installs native graphical plugins.
if(MATTERLEAST_WITHOUT_WIDGETS)
    return()
endif()

install(TARGETS matterleast-plugin-api
    EXPORT MatterLeastPluginApiTargets
    COMPONENT Development
)

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/api/"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/matterleast/plugin"
    COMPONENT Development
    FILES_MATCHING PATTERN "*.h"
)

set(MATTERLEAST_PLUGIN_API_CMAKE_DIR
    "${CMAKE_INSTALL_LIBDIR}/cmake/MatterLeastPluginApi")

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/MatterLeastPluginApiConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/MatterLeastPluginApiConfig.cmake"
    INSTALL_DESTINATION "${MATTERLEAST_PLUGIN_API_CMAKE_DIR}"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/MatterLeastPluginApiConfigVersion.cmake"
    VERSION "${MATTERLEAST_PLUGIN_API_VERSION}"
    COMPATIBILITY SameMajorVersion
)

install(EXPORT MatterLeastPluginApiTargets
    FILE MatterLeastPluginApiTargets.cmake
    NAMESPACE MatterLeast::
    DESTINATION "${MATTERLEAST_PLUGIN_API_CMAKE_DIR}"
    COMPONENT Development
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/MatterLeastPluginApiConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/MatterLeastPluginApiConfigVersion.cmake"
    DESTINATION "${MATTERLEAST_PLUGIN_API_CMAKE_DIR}"
    COMPONENT Development
)

# Bundle the seasonal visual effect on desktop; it remains a normal native
# plugin with an independent enable/disable lifecycle in Settings.
if(NOT ANDROID)
    add_subdirectory(seasonal-snow)
endif()

if(MATTERLEAST_BUILD_CALLS_GSTREAMER)
    add_subdirectory(calls-gstreamer)
endif()

function(add_directory_plugin name component source)
    set(target "matterleast-${name}")
    add_library(${target} MODULE ../directory/DirectoryPlugin.cpp "${source}")
    # moc resolves each provider's plugin.json in its own source directory.
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${target} PRIVATE matterleast-plugin-api ${ARGN})
    set(output "${CMAKE_BINARY_DIR}/plugins")
    if(CMAKE_CONFIGURATION_TYPES)
        set(output "${CMAKE_BINARY_DIR}/$<CONFIG>/plugins")
    endif()
    set_target_properties(${target} PROPERTIES PREFIX "" OUTPUT_NAME "${name}"
        LIBRARY_OUTPUT_DIRECTORY "${output}" RUNTIME_OUTPUT_DIRECTORY "${output}")
    matterleast_sign_plugin(${target}
        DESTINATION "${MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR}" COMPONENT "${component}")
    install(TARGETS ${target}
        LIBRARY DESTINATION "${MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR}" COMPONENT "${component}"
        RUNTIME DESTINATION "${MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR}" COMPONENT "${component}")
    if(BUILD_TESTING)
        add_executable(ad-plugin-test ../directory/PluginTest.cpp)
        target_link_libraries(ad-plugin-test PRIVATE matterleast-plugin-api)
        add_dependencies(ad-plugin-test ${target})
        add_test(NAME ad-plugin-test COMMAND ad-plugin-test $<TARGET_FILE:${target}>)
    endif()
endfunction()

if(WIN32 AND MATTERLEAST_ENABLE_NATIVE_PLUGINS AND MATTERLEAST_BUILD_AD_WINLDAP)
    add_subdirectory(ad-winldap)
elseif(MATTERLEAST_BUILD_AD_OPENLDAP)
    add_subdirectory(ad-openldap)
endif()
