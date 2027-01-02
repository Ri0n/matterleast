cmake_minimum_required(VERSION 3.16)

set(MATTERLEAST_VERSION "" CACHE STRING "MatterLeast version override (for example 1.0 or v1.0)")
set(MATTERLEAST_DEBIAN_EXTRA_DEPENDS "" CACHE STRING "Additional Debian runtime dependencies")
option(MATTERLEAST_BUNDLE_RU_CA "Bundle Russian Trusted CA certificates" ON)
set(MATTERLEAST_EXTRA_CA_CERTIFICATES "" CACHE STRING "Additional trusted CA certificate files (PEM or DER; semicolon-separated)")
set(version "")

if(MATTERLEAST_VERSION)
	set(version "${MATTERLEAST_VERSION}")
	string(REGEX REPLACE "^v" "" version "${version}")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.version")
	# Generated source trees and shallow clones are self-contained: when a
	# .version file is present, determining the version must not require Git.
	file(READ "${CMAKE_CURRENT_SOURCE_DIR}/.version" version)
	string(STRIP "${version}" version)
else()
	find_package(Git QUIET)
	if(Git_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
		execute_process(
			COMMAND "${GIT_EXECUTABLE}" describe --tags --abbrev=0 --match "v[0-9]*"
			WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
			RESULT_VARIABLE git_version_result
			OUTPUT_VARIABLE git_version_tag
			OUTPUT_STRIP_TRAILING_WHITESPACE
			ERROR_QUIET
		)
		if(git_version_result EQUAL 0
			AND git_version_tag MATCHES "^v[0-9]+\\.[0-9]+(\\.[0-9]+)?$")
			string(REGEX REPLACE "^v" "" version "${git_version_tag}")
		endif()
	endif()
endif()

if(NOT version)
	message(FATAL_ERROR
		"Cannot determine MatterLeast version: set MATTERLEAST_VERSION, provide .version, or use a Git checkout with a reachable v* tag")
endif()

if(NOT version MATCHES "^[0-9]+\\.[0-9]+(\\.[0-9]+)?$")
	message(FATAL_ERROR "Invalid MatterLeast version '${version}'")
endif()

project(matterleast VERSION ${version}
    DESCRIPTION "Native Qt client for Mattermost"
    HOMEPAGE_URL "https://github.com/Ri0n/matterleast"
    LANGUAGES CXX)
if(APPLE AND NOT ANDROID)
    enable_language(OBJCXX)
endif()
file(WRITE "${CMAKE_BINARY_DIR}/matterleast-version.txt" "${PROJECT_VERSION}\n")
message(STATUS "MatterLeast version: ${PROJECT_VERSION}")

# Use the distribution's native library directory, including Debian multiarch
# (lib/<triplet>) and Fedora's lib64. Keep all install paths prefix-relative.
include(GNUInstallDirs)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR
        "${CMAKE_INSTALL_LIBDIR}/matterleast/plugins")
    # Resolve relative to the installed executable, not a compiled-in /usr
    # prefix, so AppImage and custom-prefix installations remain relocatable.
    file(RELATIVE_PATH MATTERLEAST_NATIVE_PLUGIN_FROM_BINDIR
        "${CMAKE_INSTALL_FULL_BINDIR}"
        "${CMAKE_INSTALL_FULL_LIBDIR}/matterleast/plugins")
elseif(APPLE)
    # Keep native extensions separate from the Qt plugin categories.
    set(MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR
        "MatterLeast.app/Contents/PlugIns/matterleast")
else()
    # Preserve the established Windows application-local plugin layout.
    set(MATTERLEAST_NATIVE_PLUGIN_INSTALL_DIR
        "${CMAKE_INSTALL_BINDIR}/plugins")
endif()

# Both system-version minimums and fetched-source SHAs come from one lock.
include(cmake/MatterLeastDependencyLock.cmake)
# Keep the bundled QCA source revision in the dependency lock.
if(ANDROID AND MATTERLEAST_QCA_SDK_ROOT)
  matterleast_load_dependency(android_static_qca MATTERLEAST_QCA_LOCK)
else()
  matterleast_load_dependency(qca MATTERLEAST_QCA_LOCK)
endif()
matterleast_load_dependency(qtkeychain MATTERLEAST_QTKEYCHAIN_LOCK)

if(WIN32)
    enable_language(C RC)
    # Static archive reader supports Win32 and Wine without tar.exe.
    add_library(matterleast-miniz STATIC
        third_party/miniz/miniz.c
        third_party/miniz/miniz_tinfl.c
        third_party/miniz/miniz_zip.c)
    target_include_directories(matterleast-miniz PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniz")
    target_compile_definitions(matterleast-miniz PRIVATE
        MINIZ_NO_DEFLATE_APIS
        MINIZ_NO_ARCHIVE_WRITING_APIS
        MINIZ_NO_ZLIB_APIS)
endif()

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Persistent application settings have one owner. Bypassing MLOptions would
# skip its in-process state and change notifications.
file(GLOB_RECURSE SETTINGS_ACCESS_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h")
set(forbidden_settings_tokens "Q" "Settings")
string(JOIN "" forbidden_settings_type ${forbidden_settings_tokens})
foreach(source_file IN LISTS SETTINGS_ACCESS_SOURCES)
    if(source_file MATCHES "/sources/options/MLOptions\\.(cpp|h)$")
        continue()
    endif()
    file(READ "${source_file}" source_contents)
    string(FIND "${source_contents}" "${forbidden_settings_type}" settings_position)
    if(NOT settings_position EQUAL -1)
        message(FATAL_ERROR
            "Direct Qt settings access is forbidden outside MLOptions: ${source_file}")
    endif()
endforeach()

option(WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MATTERLEAST_DEBUG_UPLOAD_HEADERS
    "Compile verbose HTTP upload header logging (may expose sensitive server-specific values)" OFF)
# Keep experimental AI integration out of standard builds until the ACP migration.
option(MATTERLEAST_ENABLE_AI "Build ACP agent chat and the MatterLeast MCP bridge" OFF)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
	add_compile_options(-Wall -Wextra)
	if(WARNINGS_AS_ERRORS)
		# Keep intentional preprocessor #warning diagnostics visible, but non-fatal.
		add_compile_options(-Werror -Wno-error=cpp)
	endif()
elseif(MSVC)
	add_compile_options(/W4)
	if(WARNINGS_AS_ERRORS)
		add_compile_options(/WX)
	endif()
endif()

set(APPID "matterleast")
set(PRODUCT_NAME "MatterLeast")
set(PRODUCT_VENDOR "MatterLeast contributors")
set(DESKTOP_ID "io.github.Ri0n.MatterLeast")

option(QT_6 "Prefer Qt6" ON)
option(BUILD_MULTIMEDIA "Enable Multimedia" OFF)

option(MATTERLEAST_BUILD_TUI "Build the interactive Linux terminal frontend" OFF)
option(MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY
    "Build only the extracted QtCore libraries and their tests (not a client)" OFF)
option(MATTERLEAST_BUILD_HEADLESS_RUNTIME_ONLY
    "Build the production application runtime and its non-graphical tests" OFF)
if(MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY AND MATTERLEAST_BUILD_HEADLESS_RUNTIME_ONLY)
    message(FATAL_ERROR "Select only one headless build configuration")
endif()

if(IOS)
    set(MATTERLEAST_BUILD_QUICK_FRONTEND ON)
    set(MATTERLEAST_BUNDLED_QCA ON)
    set(BUILD_TESTING OFF)
endif()
option(MATTERLEAST_BUILD_QUICK_FRONTEND
    "Build the separate Qt Quick mobile frontend (also on a development host)" ${ANDROID})
if(MATTERLEAST_BUILD_QUICK_FRONTEND AND
   (MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY OR MATTERLEAST_BUILD_HEADLESS_RUNTIME_ONLY))
    message(FATAL_ERROR "Select either the Quick frontend or a headless-only build")
endif()
if(ANDROID AND NOT MATTERLEAST_BUILD_QUICK_FRONTEND)
    message(FATAL_ERROR "Android requires the Qt Quick frontend")
endif()
if(MATTERLEAST_BUILD_TUI)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MATTERLEAST_BUILD_QUICK_FRONTEND
       OR MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY OR MATTERLEAST_BUILD_HEADLESS_RUNTIME_ONLY)
        message(FATAL_ERROR "The terminal frontend requires a separate Linux build")
    endif()
endif()
set(MATTERLEAST_WITHOUT_WIDGETS OFF)
if(MATTERLEAST_BUILD_TUI OR MATTERLEAST_BUILD_QUICK_FRONTEND OR MATTERLEAST_BUILD_HEADLESS_RUNTIME_ONLY)
    set(MATTERLEAST_WITHOUT_WIDGETS ON)
endif()
# These switches control optional desktop-only implementations. Qt Quick
# links its own Multimedia module independently. Keep cached desktop
# preferences intact when a kit supplies them to a non-Widgets build.
if(MATTERLEAST_WITHOUT_WIDGETS OR MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY)
    if(BUILD_MULTIMEDIA OR MATTERLEAST_ENABLE_AI)
        message(STATUS "Ignoring desktop multimedia and AI options in non-Widgets build")
    endif()
    set(BUILD_MULTIMEDIA OFF)
    set(MATTERLEAST_ENABLE_AI OFF)
endif()

# Keep configuration local to each build: Android and desktop may use the
# same checkout with different multimedia settings. Remove the obsolete
# generated source-tree header so quoted includes cannot resolve to it.
file(REMOVE "${CMAKE_CURRENT_SOURCE_DIR}/sources/build-config.h")
configure_file(build-config.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/build-config.h")
include_directories(BEFORE "${CMAKE_CURRENT_BINARY_DIR}/generated")

if(ANDROID)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if(NOT MATTERLEAST_QCA_SDK_ROOT)
        set(MATTERLEAST_BUNDLED_QCA ON)
    endif()
    set(BUILD_TESTING OFF CACHE BOOL "Host-side tests are not Android executables")
endif()

find_package(Qt6 COMPONENTS Core QUIET)
if(Qt6_FOUND AND QT_6)
    set(QT_VERSION_MAJOR 6)
else()
    set(QT_VERSION_MAJOR 5)
endif()

if(MATTERLEAST_BUILD_TUI AND NOT QT_VERSION_MAJOR EQUAL 6)
    message(FATAL_ERROR "The terminal frontend requires Qt 6")
endif()
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Core REQUIRED)
if(MATTERLEAST_BUILD_QUICK_FRONTEND)
    if(NOT QT_VERSION_MAJOR EQUAL 6)
        message(FATAL_ERROR "The mobile frontend requires Qt 6")
    endif()
    find_package(Qt6 6.8 REQUIRED COMPONENTS Gui Svg Qml Quick QuickControls2 Multimedia)
endif()
include(cmake/MatterLeastModels.cmake)
if(NOT MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY)
    add_library(matterleast-core STATIC)
    if(NOT MATTERLEAST_WITHOUT_WIDGETS)
        add_library(matterleast-widgets OBJECT)
    endif()
endif()
# These directories own the model subset and, when requested, runtime/UI sources.
foreach(subsystem IN ITEMS backend channel-tree migrations navigation long-list workspaces)
    add_subdirectory(sources/${subsystem})
endforeach()
add_subdirectory(sources/settings-form)
add_subdirectory(sources/options)

if(MATTERLEAST_BUILD_HEADLESS_MODELS_ONLY)
    include(CTest)
    if(BUILD_TESTING)
        find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Test REQUIRED)
        add_subdirectory(tests/headless-models "${CMAKE_CURRENT_BINARY_DIR}/tests")
    endif()
    return()
endif()

find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Network Sql WebSockets REQUIRED)

if(NOT MATTERLEAST_WITHOUT_WIDGETS)
    find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Widgets Svg REQUIRED)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(Qt${QT_VERSION_MAJOR} COMPONENTS DBus QUIET)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(MATTERLEAST_HUNSPELL QUIET IMPORTED_TARGET hunspell)
        endif()
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
	find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Test REQUIRED)
endif()

if(TARGET matterleast-widgets OR MATTERLEAST_BUILD_QUICK_FRONTEND)
    # The Qite scheduler requires only QtGui. Quick shares it without
    # linking the Widgets text controller or optional desktop multimedia.
    # Pin the exact reviewed revision; local/offline builds may set
    # FETCHCONTENT_SOURCE_DIR_MATTERLEAST_QITE to an existing checkout.
    include(FetchContent)
    FetchContent_Declare(matterleast_qite
        GIT_REPOSITORY https://github.com/Ri0n/qite.git
        GIT_TAG c79521f55c73e4bc93b3ad5e55a73fd94307776e)
    # Qite has no top-level CMakeLists.txt, so MakeAvailable fetches the
    # pinned sources without adding any of its demo or test targets.
    # This avoids deprecated FetchContent_Populate() on CMake 4.2+.
    FetchContent_MakeAvailable(matterleast_qite)
    add_library(matterleast-qite STATIC
        "${matterleast_qite_SOURCE_DIR}/libqite/qiteanimation.cpp")
    target_include_directories(matterleast-qite PUBLIC
        "${matterleast_qite_SOURCE_DIR}/libqite")
    target_link_libraries(matterleast-qite PUBLIC Qt${QT_VERSION_MAJOR}::Gui)
    if(TARGET matterleast-widgets)
        target_sources(matterleast-qite PRIVATE "${matterleast_qite_SOURCE_DIR}/libqite/qite.cpp")
        target_link_libraries(matterleast-qite PUBLIC Qt${QT_VERSION_MAJOR}::Widgets)
    endif()
    set_target_properties(matterleast-qite PROPERTIES CXX_STANDARD 17)
    if(BUILD_MULTIMEDIA)
        find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Multimedia REQUIRED)
        target_sources(matterleast-qite PRIVATE
            "${matterleast_qite_SOURCE_DIR}/libqite/qitemedia.cpp"
            "${matterleast_qite_SOURCE_DIR}/libqite/qitevideo.cpp"
            "${matterleast_qite_SOURCE_DIR}/libqite/qitevideoframe.cpp")
        target_link_libraries(matterleast-qite PUBLIC Qt${QT_VERSION_MAJOR}::Multimedia)
    endif()
endif()

# Keep native plugin policy independent of authentication.
option(MATTERLEAST_ENABLE_NATIVE_PLUGINS "Allow loading native MatterLeast plugins" ON)
option(MATTERLEAST_BUILD_AD_WINLDAP "Bundle the Windows Active Directory plugin" ${WIN32})
option(MATTERLEAST_BUILD_AD_OPENLDAP "Build the optional Linux Active Directory plugin" OFF)
if(MATTERLEAST_BUILD_AD_OPENLDAP AND (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
    OR MATTERLEAST_WITHOUT_WIDGETS OR NOT MATTERLEAST_ENABLE_NATIVE_PLUGINS))
    message(FATAL_ERROR "OpenLDAP directory support requires Linux desktop and native plugins")
endif()
# Optional Linux audio Calls module. The main MatterLeast target never links
# against GStreamer; enable only when packaging the separate Calls plugin.
option(MATTERLEAST_BUILD_CALLS_GSTREAMER "Build optional GStreamer Calls plugin" OFF)
if(MATTERLEAST_BUILD_TUI AND MATTERLEAST_BUILD_CALLS_GSTREAMER)
    message(FATAL_ERROR "The terminal frontend does not support the Calls plugin")
endif()
if(MATTERLEAST_BUILD_CALLS_GSTREAMER
   AND (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
        OR NOT MATTERLEAST_ENABLE_NATIVE_PLUGINS))
    message(FATAL_ERROR "GStreamer Calls requires Linux and native plugins")
endif()

# Android defaults to the pinned fallback when the SDK has no QtKeychain.
# Desktop builds require a system package unless explicitly opted in.
set(_matterleast_system_keychain_target "")
set(MATTERLEAST_QTKEYCHAIN_SDK_ROOT "" CACHE PATH "Use a pinned static Qt 6 QtKeychain SDK")
if(MATTERLEAST_QTKEYCHAIN_SDK_ROOT)
  if(NOT QT_VERSION_MAJOR EQUAL 6 OR (DEFINED MATTERLEAST_USE_KEYCHAIN AND NOT MATTERLEAST_USE_KEYCHAIN))
    message(FATAL_ERROR "The QtKeychain SDK requires enabled Qt 6 keychain support")
  endif()
  file(READ "${MATTERLEAST_QTKEYCHAIN_SDK_ROOT}/QT-SDK-VERSION.txt" _keychain_sdk_qt)
  file(READ "${MATTERLEAST_QTKEYCHAIN_SDK_ROOT}/QTKEYCHAIN-SDK-COMMIT.txt" _keychain_sdk_commit)
  string(STRIP "${_keychain_sdk_qt}" _keychain_sdk_qt)
  string(STRIP "${_keychain_sdk_commit}" _keychain_sdk_commit)
  if(NOT _keychain_sdk_qt STREQUAL Qt6Core_VERSION OR NOT _keychain_sdk_commit STREQUAL MATTERLEAST_QTKEYCHAIN_LOCK_COMMIT)
    message(FATAL_ERROR "QtKeychain SDK does not match the selected Qt version and dependency lock")
  endif()
  string(REGEX REPLACE "^v" "" _keychain_sdk_version "${MATTERLEAST_QTKEYCHAIN_LOCK_TAG}")
  set(Qt6Keychain_DIR "${MATTERLEAST_QTKEYCHAIN_SDK_ROOT}/lib/cmake/Qt6Keychain" CACHE PATH "Pinned QtKeychain SDK package" FORCE)
  find_package(Qt6Keychain "${_keychain_sdk_version}" EXACT CONFIG REQUIRED PATHS "${Qt6Keychain_DIR}" NO_DEFAULT_PATH)
  if(NOT TARGET Qt6Keychain::Qt6Keychain)
    message(FATAL_ERROR "The QtKeychain SDK must export Qt6Keychain::Qt6Keychain")
  endif()
  get_target_property(_keychain_sdk_type Qt6Keychain::Qt6Keychain TYPE)
  if(NOT _keychain_sdk_type STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "The QtKeychain SDK must provide a static library")
  endif()
  set(_matterleast_system_keychain_target Qt6Keychain::Qt6Keychain)
elseif(NOT DEFINED MATTERLEAST_USE_KEYCHAIN OR MATTERLEAST_USE_KEYCHAIN)
  find_package(Qt${QT_VERSION_MAJOR}Keychain
    ${MATTERLEAST_QTKEYCHAIN_LOCK_MIN_VERSION} CONFIG QUIET)
  if(TARGET Qt${QT_VERSION_MAJOR}Keychain::Qt${QT_VERSION_MAJOR}Keychain)
    set(_matterleast_system_keychain_target
        Qt${QT_VERSION_MAJOR}Keychain::Qt${QT_VERSION_MAJOR}Keychain)
  elseif(TARGET qt${QT_VERSION_MAJOR}keychain)
    set(_matterleast_system_keychain_target qt${QT_VERSION_MAJOR}keychain)
  endif()
endif()
if(NOT ANDROID AND NOT IOS AND NOT DEFINED MATTERLEAST_USE_KEYCHAIN AND NOT _matterleast_system_keychain_target)
  message(FATAL_ERROR
    "Qt${QT_VERSION_MAJOR}Keychain >= ${MATTERLEAST_QTKEYCHAIN_LOCK_MIN_VERSION} was not found. "
    "Install the matching QtKeychain development package, set "
    "-DMATTERLEAST_USE_KEYCHAIN=ON to allow the pinned bundled library, or "
    "explicitly set -DMATTERLEAST_USE_KEYCHAIN=OFF to build without saved login sessions.")
endif()
option(MATTERLEAST_USE_KEYCHAIN
  "Store saved login sessions in the platform keyring (allows bundled QtKeychain)"
  ON)
option(MATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN
  "Fail if the system QtKeychain development package is unavailable" OFF)
if(MATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN)
  if(NOT MATTERLEAST_USE_KEYCHAIN)
    message(FATAL_ERROR "System QtKeychain is required but keychain support is disabled")
  endif()
  if(NOT _matterleast_system_keychain_target)
    message(FATAL_ERROR
      "System Qt${QT_VERSION_MAJOR}Keychain >= ${MATTERLEAST_QTKEYCHAIN_LOCK_MIN_VERSION} "
      "is required; install its development package. Bundled fallback is prohibited.")
  endif()
endif()

# Corporate builds embed only a PUBLIC RSA verification key. Signing uses
# an external private key, never checked into the source tree or application.
set(MATTERLEAST_PLUGIN_VERIFY_KEY_FILE "" CACHE FILEPATH
    "PEM RSA public key: require RSA PKCS#1 v1.5 / SHA-256 detached signatures on native plugins")
set(MATTERLEAST_PLUGIN_SIGNING_KEY_FILE "" CACHE FILEPATH
    "PEM RSA private key for signing bundled plugins; use only in trusted packaging")
if(MATTERLEAST_PLUGIN_VERIFY_KEY_FILE)
  if(NOT EXISTS "${MATTERLEAST_PLUGIN_VERIFY_KEY_FILE}")
    message(FATAL_ERROR "Plugin verification public key does not exist")
  endif()
  file(READ "${MATTERLEAST_PLUGIN_VERIFY_KEY_FILE}" MATTERLEAST_PLUGIN_PUBLIC_KEY_PEM)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
  configure_file(sources/plugins/TrustedPluginKey.h.in
                 "${CMAKE_CURRENT_BINARY_DIR}/generated/TrustedPluginKey.h" @ONLY)
endif()
if(MATTERLEAST_PLUGIN_SIGNING_KEY_FILE)
  if(NOT MATTERLEAST_PLUGIN_VERIFY_KEY_FILE)
    message(FATAL_ERROR "Signing requires configuring the matching verification key")
  endif()
  if(NOT EXISTS "${MATTERLEAST_PLUGIN_SIGNING_KEY_FILE}")
    message(FATAL_ERROR "Plugin signing private key file does not exist")
  endif()
  find_program(MATTERLEAST_OPENSSL_EXECUTABLE openssl)
  if(NOT MATTERLEAST_OPENSSL_EXECUTABLE)
    message(FATAL_ERROR "OpenSSL CLI is needed when signing bundled native plugins")
  endif()
endif()

include(cmake/MatterLeastUpdatePolicy.cmake)

if(MATTERLEAST_USE_KEYCHAIN)
  if(_matterleast_system_keychain_target)
    set(MATTERLEAST_KEYCHAIN_TARGET ${_matterleast_system_keychain_target})
    message(STATUS "MatterLeast keychain: ON (system Qt${QT_VERSION_MAJOR}Keychain)")
  else()
    message(STATUS "MatterLeast keychain: ON (bundled QtKeychain)")
    include(FetchContent)
    set(_matterleast_saved_build_testing ${BUILD_TESTING})
    set(_matterleast_saved_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_TESTING OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TRANSLATIONS OFF)
    if(QT_VERSION_MAJOR EQUAL 5)
      set(BUILD_WITH_QT5 ON)
    else()
      set(BUILD_WITH_QT5 OFF)
    endif()
    if(UNIX AND NOT APPLE AND NOT ANDROID)
      find_package(PkgConfig QUIET)
      if(PkgConfig_FOUND)
        pkg_check_modules(MATTERLEAST_LIBSECRET QUIET libsecret-1)
      endif()
      # QtKeychain's option() uses the OLD CMP0077 policy on older CMake:
      # a normal variable is silently discarded and it defaults back to ON.
      set(LIBSECRET_SUPPORT ${MATTERLEAST_LIBSECRET_FOUND}
          CACHE BOOL "Enable QtKeychain libsecret backend if available" FORCE)
    endif()
    set(_keychain_patch "")
    if(ANDROID)
      get_target_property(_keychain_qt_type Qt6::Core TYPE)
      if(_keychain_qt_type STREQUAL "STATIC_LIBRARY")
        set(_keychain_patch PATCH_COMMAND patch --batch -F0 -p1 -i
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/qtkeychain-static-android.patch")
      endif()
    endif()
    FetchContent_Declare(matterleast_qtkeychain
      ${_keychain_patch}
      URL https://codeload.github.com/frankosterfeld/qtkeychain/tar.gz/${MATTERLEAST_QTKEYCHAIN_LOCK_COMMIT}
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(matterleast_qtkeychain)
    # QtKeychain 0.17 emits upstream warnings that vary across compiler and
    # libsecret versions (including callback casts and incomplete SecretSchema
    # initializers). Keep them visible, but restrict -Werror to MatterLeast.
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
      target_compile_options(qt${QT_VERSION_MAJOR}keychain PRIVATE -Wno-error)
    elseif(MSVC)
      # QtKeychain 0.17 has warnings in its Windows Credential Store backend.
      target_compile_options(qt${QT_VERSION_MAJOR}keychain PRIVATE /WX-)
    endif()
    set(BUILD_TESTING ${_matterleast_saved_build_testing})
    set(BUILD_SHARED_LIBS ${_matterleast_saved_shared_libs})
    set(MATTERLEAST_KEYCHAIN_TARGET qt${QT_VERSION_MAJOR}keychain)
  endif()
else()
  message(STATUS "MatterLeast keychain: OFF (explicitly disabled)")
endif()

# Prefer a sufficiently recent system QCA3, then QCA2, then locked QCA3.
include(cmake/MatterLeastQcaSelection.cmake)
if(NOT MATTERLEAST_QCA_TARGET)
  message(STATUS "MatterLeast QCA: fetching ${MATTERLEAST_QCA_LOCK_TAG} (${MATTERLEAST_QCA_LOCK_COMMIT})")
  include(FetchContent)
  # Embedded QCA's optional Doxygen rule assumes it is the top-level source.
  # Documentation is not part of our dependency build.
  set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen TRUE)
  set(BUILD_TESTS OFF CACHE BOOL "QCA tests" FORCE)
  set(BUILD_TOOLS OFF CACHE BOOL "QCA tools" FORCE)
  # Build only the platform's native provider. On Windows the QCA master
  # wincrypto plugin supports AES-256-GCM and RSA/SHA-256 through CNG.
  if(ANDROID)
    set(_matterleast_qca_plugin "android")
    set(QCA_ANDROID_OPENSSL_FETCH OFF CACHE BOOL "No OpenSSL QCA provider on Android" FORCE)
  elseif(WIN32)
    set(_matterleast_qca_plugin "wincrypto")
  else()
    set(_matterleast_qca_plugin "ossl")
  endif()
  set(BUILD_PLUGINS "${_matterleast_qca_plugin}" CACHE STRING "Single QCA provider" FORCE)
  foreach(_qca_candidate IN ITEMS
          android botan cyrus-sasl gcrypt gnupg logger nss ossl pkcs11 softstore wincrypto)
    if(_qca_candidate STREQUAL _matterleast_qca_plugin)
      set(_qca_enabled "yes")
    else()
      set(_qca_enabled "no")
    endif()
    set(WITH_${_qca_candidate}_PLUGIN "${_qca_enabled}"
        CACHE STRING "Selected QCA provider" FORCE)
  endforeach()
  # Static core + provider: no extra QCA DLL or plugin is packaged.
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "QCA static library" FORCE)
  set(LOAD_SHARED_PLUGINS OFF CACHE BOOL "Disable QCA runtime plugin scanning" FORCE)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  # QCA is a private embedded dependency: do not install its SDK archives
  # into MatterLeast's runtime DEB/RPM/NSIS/AppImage staging tree.
  set(DEVELOPER_MODE ON CACHE BOOL "Do not install embedded QCA SDK" FORCE)
  if(QT_VERSION_MAJOR EQUAL 6)
    set(BUILD_WITH_QT6 ON CACHE BOOL "QCA Qt version" FORCE)
  else()
    set(BUILD_WITH_QT6 OFF CACHE BOOL "QCA Qt version" FORCE)
  endif()
  # SHA-addressed source archives have no reliable git-describe context.
  # Compile the exact released version recorded in dependencies.lock.json.
  set(QCA_VERSION "${MATTERLEAST_QCA_LOCK_TAG}" CACHE STRING
      "Version of the pinned bundled QCA release" FORCE)
  FetchContent_Declare(matterleast_qca
    URL https://codeload.github.com/psi-im/qca/tar.gz/${MATTERLEAST_QCA_LOCK_COMMIT}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  # Do not inherit MatterLeast's warnings-as-errors policy in any QCA
  # target, including internal portable primitives added by new releases.
  get_directory_property(_matterleast_compile_options COMPILE_OPTIONS)
  set(_matterleast_qca_compile_options ${_matterleast_compile_options})
  list(REMOVE_ITEM _matterleast_qca_compile_options -Werror -Wno-error=cpp /WX)
  set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "${_matterleast_qca_compile_options}")
  FetchContent_MakeAvailable(matterleast_qca)
  set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "${_matterleast_compile_options}")
  # Fail if an unexpected upstream QCA provider becomes enabled.
  foreach(_matterleast_qca_provider IN LISTS PLUGINS)
    if(NOT _matterleast_qca_provider STREQUAL _matterleast_qca_plugin)
      if(TARGET qca-${_matterleast_qca_provider}
          OR WITH_${_matterleast_qca_provider}_PLUGIN_INTERNAL)
        message(FATAL_ERROR
          "Unexpected bundled QCA provider: qca-${_matterleast_qca_provider}")
      endif()
    endif()
  endforeach()
  # QCA generates qca_export.h in its own build directory but
  # assumes CMAKE_BINARY_DIR points there. Supply the directory explicitly
  # when it is embedded inside another project.
  target_include_directories(qca3-qt${QT_VERSION_MAJOR} PUBLIC
    "$<BUILD_INTERFACE:${matterleast_qca_SOURCE_DIR}/include/QtCrypto>"
    "$<BUILD_INTERFACE:${matterleast_qca_BINARY_DIR}>"
    "$<BUILD_INTERFACE:${CMAKE_BINARY_DIR}>")
  if(TARGET qca-${_matterleast_qca_plugin})
    target_include_directories(qca-${_matterleast_qca_plugin} PRIVATE "${matterleast_qca_BINARY_DIR}")
  endif()
  if(NOT TARGET Qca3::Qca OR NOT TARGET qca-${_matterleast_qca_plugin})
    message(FATAL_ERROR "Bundled QCA must provide qca-${_matterleast_qca_plugin}")
  endif()
  get_target_property(_matterleast_qca_type qca3-qt${QT_VERSION_MAJOR} TYPE)
  get_target_property(_matterleast_provider_type qca-${_matterleast_qca_plugin} TYPE)
  if(NOT _matterleast_qca_type STREQUAL "STATIC_LIBRARY"
      OR NOT _matterleast_provider_type STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "Bundled QCA and native provider must both be static")
  endif()
  set(MATTERLEAST_QCA_TARGET Qca3::Qca)
  set(MATTERLEAST_QCA_STATIC_PROVIDER_TARGET qca-${_matterleast_qca_plugin})
  set(MATTERLEAST_QCA_PROVIDER "bundled-qca3")
endif()
message(STATUS "MatterLeast QCA: ${MATTERLEAST_QCA_PROVIDER} (${MATTERLEAST_QCA_TARGET})")

# Consumers use one interface so tests and the application always link the
# static crypto provider and import its Qt plugin registration together.
add_library(matterleast-crypto STATIC)
set_target_properties(matterleast-crypto PROPERTIES AUTOUIC OFF AUTORCC OFF)
target_link_libraries(matterleast-crypto PUBLIC ${MATTERLEAST_QCA_TARGET})
if(MATTERLEAST_QCA_STATIC_PROVIDER_TARGET)
  target_link_libraries(matterleast-crypto PUBLIC ${MATTERLEAST_QCA_STATIC_PROVIDER_TARGET})
  if(ANDROID)
    target_compile_definitions(matterleast-crypto PUBLIC
      QCA_STATIC MATTERLEAST_STATIC_QCA_ANDROID)
  elseif(WIN32)
    target_compile_definitions(matterleast-crypto PUBLIC
      QCA_STATIC MATTERLEAST_STATIC_QCA_WINCRYPTO)
  else()
    target_compile_definitions(matterleast-crypto PUBLIC
      QCA_STATIC MATTERLEAST_STATIC_QCA_OSSL)
  endif()
endif()

include_directories(${Qt${QT_VERSION_MAJOR}Network_INCLUDE_DIRS} sources/)
add_subdirectory(plugins)

# Real shared runtime. Each subsystem declares its own source ownership.
# The desktop target consumes this exact library, not a second compilation.
set_target_properties(matterleast-core PROPERTIES AUTOUIC OFF AUTORCC OFF)
target_include_directories(matterleast-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")
target_include_directories(matterleast-core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(matterleast-core PUBLIC
    matterleast-models matterleast-settings matterleast-crypto matterleast-plugin-api
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network
    Qt${QT_VERSION_MAJOR}::Sql Qt${QT_VERSION_MAJOR}::WebSockets)
if(MATTERLEAST_USE_KEYCHAIN)
    target_link_libraries(matterleast-core PUBLIC ${MATTERLEAST_KEYCHAIN_TARGET})
    target_compile_definitions(matterleast-core PRIVATE MATTERLEAST_HAVE_KEYCHAIN)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(Qt${QT_VERSION_MAJOR} COMPONENTS DBus REQUIRED)
        target_link_libraries(matterleast-core PRIVATE Qt${QT_VERSION_MAJOR}::DBus)
        target_compile_definitions(matterleast-core PRIVATE MATTERLEAST_CHECK_SECRET_SERVICE)
    endif()
endif()
if(MATTERLEAST_DEBUG_UPLOAD_HEADERS)
    target_compile_definitions(matterleast-core PRIVATE MATTERLEAST_DEBUG_UPLOAD_HEADERS)
endif()
if(NOT MATTERLEAST_ENABLE_NATIVE_PLUGINS OR MATTERLEAST_WITHOUT_WIDGETS)
    target_compile_definitions(matterleast-core PRIVATE MATTERLEAST_NATIVE_PLUGINS_DISABLED)
elseif(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The bridge is present even if the optional module is packaged separately.
    target_compile_definitions(matterleast-core PUBLIC MATTERLEAST_DIRECTORY_PLUGIN)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(matterleast-core PRIVATE
      "MATTERLEAST_SYSTEM_PLUGIN_RELATIVE_DIR=\"${MATTERLEAST_NATIVE_PLUGIN_FROM_BINDIR}\"")
endif()
if(MATTERLEAST_PLUGIN_VERIFY_KEY_FILE)
    target_compile_definitions(matterleast-core PRIVATE MATTERLEAST_TRUSTED_PLUGINS_ONLY)
endif()
foreach(subsystem IN ITEMS application config crypto chat-area notifications plugins reactions)
    add_subdirectory(sources/${subsystem})
endforeach()

include(cmake/MatterLeastExtraCa.cmake)
set(_matterleast_ca_files ${MATTERLEAST_EXTRA_CA_CERTIFICATES})
if(MATTERLEAST_BUNDLE_RU_CA)
    list(PREPEND _matterleast_ca_files "${CMAKE_CURRENT_SOURCE_DIR}/certificates/matterleast-ruca-bundle.pem")
endif()
matterleast_embed_extra_ca(matterleast-core ${_matterleast_ca_files})
if(BUILD_TESTING AND NOT ANDROID)
    add_subdirectory(tests/extra-ca)
endif()

include(cmake/MatterLeastTranslations.cmake)

if(MATTERLEAST_BUILD_QUICK_FRONTEND)
    add_subdirectory(sources/graphics)
    add_subdirectory(sources/mobile)
    return()
endif()

if(MATTERLEAST_BUILD_TUI OR MATTERLEAST_BUILD_HEADLESS_RUNTIME_ONLY)
    if(MATTERLEAST_BUILD_TUI)
        add_subdirectory(sources/terminal)
        if(BUILD_TESTING)
            add_subdirectory(tests/terminal)
        endif()
    endif()
    if(BUILD_TESTING)
        add_subdirectory(tests/headless-models "${CMAKE_CURRENT_BINARY_DIR}/tests")
        add_subdirectory(tests/headless-runtime "${CMAKE_CURRENT_BINARY_DIR}/tests/runtime")
    endif()
    return()
endif()

add_subdirectory(third_party/QSourceHighlite)

# Desktop implementation and optional graphical adapters.
if(NOT ANDROID)
  add_subdirectory(sources)
  # Build the spell checker once and share its real implementation between
  # the application and isolated composer tests. The former standalone test
  # compiled MessageTextEditWidget.cpp without its SpellChecker definitions,
  # producing undefined symbols on Linux and Windows.
  add_library(matterleast-spellcheck STATIC
    sources/spellcheck/SpellChecker.cpp
    sources/spellcheck/SpellChecker.h
    sources/spellcheck/SpellBackendFallback.cpp
    sources/spellcheck/SpellBackendHunspell.cpp
    sources/spellcheck/SpellBackendWindows.cpp)
  target_include_directories(matterleast-spellcheck PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/sources")
  target_link_libraries(matterleast-spellcheck PUBLIC Qt${QT_VERSION_MAJOR}::Widgets matterleast-settings)
  if(APPLE)
    target_sources(matterleast-spellcheck PRIVATE sources/spellcheck/SpellBackendMac.mm)
    target_link_libraries(matterleast-spellcheck PUBLIC "-framework AppKit")
  elseif(WIN32)
    target_link_libraries(matterleast-spellcheck PUBLIC ole32)
  elseif(TARGET PkgConfig::MATTERLEAST_HUNSPELL)
    target_link_libraries(matterleast-spellcheck PUBLIC PkgConfig::MATTERLEAST_HUNSPELL)
    target_compile_definitions(matterleast-spellcheck PRIVATE MATTERLEAST_HAVE_HUNSPELL)
    message(STATUS "MatterLeast spell check: Hunspell enabled")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(WARNING "Hunspell development files not found: spell check disabled")
  endif()

  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The optional Wayland protocol binding is generated as C.
    include(CheckLanguage)
    check_language(C)
    if(CMAKE_C_COMPILER)
      enable_language(C)
    endif()
  endif()
  add_subdirectory(sources/platform/desktop/activity)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    add_subdirectory(sources/platform/linux/network)
  endif()
  target_compile_definitions(matterleast-widgets PUBLIC MATTERLEAST_HAVE_GRAPHICS)
  target_link_libraries(matterleast-widgets PUBLIC matterleast-core matterleast-desktop-activity)
  if(MATTERLEAST_ENABLE_AI)
    target_compile_definitions(matterleast-widgets PUBLIC MATTERLEAST_ENABLE_AI)
  endif()
  target_link_libraries(matterleast-widgets PUBLIC
    matterleast-spellcheck matterleast-qite Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::Svg qsourcehighlite)
  if(NOT MATTERLEAST_ENABLE_UPDATE_CHECKS)
    target_compile_definitions(matterleast-widgets PUBLIC MATTERLEAST_UPDATES_DISABLED)
  endif()
  target_include_directories(matterleast-widgets PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  if(BUILD_MULTIMEDIA)
    # matterleast-widgets compiles the multimedia-aware production sources. Keep
    # those Qt modules in its public link interface so integration tests that
    # consume the object library inherit the same link requirements instead of
    # duplicating them target by target.
    target_link_libraries(matterleast-widgets PUBLIC matterleast-voice)
    # The voice recorder is a private optional implementation; Qt Multimedia
    # is not required by non-multimedia distribution builds.
    target_compile_definitions(matterleast-widgets PRIVATE
      MATTERLEAST_VOICE_RECORDING MATTERLEAST_RINGTONE_MULTIMEDIA)
  endif()
  if(TARGET Qt${QT_VERSION_MAJOR}::DBus)
    target_link_libraries(matterleast-widgets PUBLIC Qt${QT_VERSION_MAJOR}::DBus)
    target_compile_definitions(matterleast-widgets PRIVATE MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS)
  endif()
  include(GNUInstallDirs)
  if(MATTERLEAST_ENABLE_AI)
    add_executable(matterleast-mcp-stdio sources/ai/McpStdioBridge.cpp)
    target_link_libraries(matterleast-mcp-stdio PRIVATE
      Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network)
    install(TARGETS matterleast-mcp-stdio RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
            COMPONENT Runtime)
  endif()
  add_executable(${APPID} sources/main.cpp resource.qrc)
  if(APPLE)
    if(MATTERLEAST_ENABLE_UPDATE_CHECKS)
      set(MATTERLEAST_MAC_INSTALL_ID "" CACHE STRING "Immutable macOS package identity")
      if(NOT MATTERLEAST_MAC_INSTALL_ID)
        set(MATTERLEAST_MAC_INSTALL_ID "v${PROJECT_VERSION}")
      elseif(NOT MATTERLEAST_MAC_INSTALL_ID MATCHES "^[a-zA-Z0-9.-]+$")
        message(FATAL_ERROR "Invalid macOS package identity")
      endif()
      target_compile_definitions(${APPID} PRIVATE MATTERLEAST_BUILD_ID="${MATTERLEAST_MAC_INSTALL_ID}")
      add_executable(MatterLeastBundleUpdater sources/update/mac/BundleUpdater.cpp)
      target_link_options(MatterLeastBundleUpdater PRIVATE "-Wl,-headerpad_max_install_names")
      set_target_properties(MatterLeastBundleUpdater PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
      install(TARGETS MatterLeastBundleUpdater RUNTIME DESTINATION "${PRODUCT_NAME}.app/Contents/MacOS" COMPONENT Runtime)
      install(FILES sources/update/mac/prepare.sh DESTINATION "${PRODUCT_NAME}.app/Contents/Resources" COMPONENT Runtime)
    endif()
    set(_mac_icon "${CMAKE_CURRENT_SOURCE_DIR}/resources/matterleast.icns")
    set_source_files_properties("${_mac_icon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(${APPID} PRIVATE "${_mac_icon}")
    # Strip local symbols while linking, before bundle relocation and signing.
    target_link_options(${APPID} PRIVATE "$<$<CONFIG:Release>:LINKER:-dead_strip,-x>")
    if(CMAKE_CROSSCOMPILING)
      target_link_options(${APPID} PRIVATE "LINKER:-map,${CMAKE_BINARY_DIR}/matterleast.map")
    endif()
    set_target_properties(${APPID} PROPERTIES
      MACOSX_BUNDLE TRUE
      OUTPUT_NAME "${PRODUCT_NAME}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${DESKTOP_ID}"
      MACOSX_BUNDLE_BUNDLE_NAME "${PRODUCT_NAME}"
      MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
      MACOSX_BUNDLE_ICON_FILE "matterleast.icns"
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/MatterLeast.Info.plist.in")
  endif()

  target_link_libraries(${APPID} PRIVATE matterleast-widgets)
  matterleast_configure_translations(${APPID})
  if(TARGET matterleast-linux-network)
    target_link_libraries(${APPID} PRIVATE matterleast-linux-network)
    target_compile_definitions(${APPID} PRIVATE MATTERLEAST_HAVE_LINUX_ROUTE_OBSERVER)
  endif()
  target_compile_definitions(${APPID} PRIVATE MATTERLEAST_BUILD_VERSION="${PROJECT_VERSION}")
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Retain <build-output>/plugins for direct developer runs, but distinguish
    # that from the installed /usr/bin binary. This also handles multi-config
    # generators, where the executable and plugins both live in <build>/<config>.
    target_compile_definitions(matterleast-core PRIVATE
      "MATTERLEAST_BUILD_EXECUTABLE_DIR=\"$<TARGET_FILE_DIR:${APPID}>\"")
  endif()

  if(WIN32)
    # Keep Windows Explorer/AV/product metadata tied to the same version that
    # CMake and CPack publish. A fourth numeric component is required by PE.
    set(MATTERLEAST_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
    if(MATTERLEAST_VERSION_PATCH STREQUAL "")
      set(MATTERLEAST_VERSION_PATCH 0)
    endif()
    # The configured .rc lives in the build tree, so make the icon path
    # independent of the resource file's output location. Forward slashes are
    # accepted by the Windows resource compiler and avoid RC string escaping.
    file(TO_CMAKE_PATH
      "${CMAKE_CURRENT_SOURCE_DIR}/resources/matterleast.ico"
      MATTERLEAST_WINDOWS_ICON)
    configure_file(
      resources/matterleast.rc
      "${CMAKE_CURRENT_BINARY_DIR}/matterleast.rc"
      @ONLY)
    set(MATTERLEAST_WINDOWS_FILE_VERSION
      "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${MATTERLEAST_VERSION_PATCH}.0")
    target_sources(${APPID} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/matterleast.rc")
    set_property(TARGET ${APPID} PROPERTY WIN32_EXECUTABLE true)

    # A permanent Win32 launcher and a version-owned atomic switcher.
    # For nightly packages, this identity must equal the manifest buildId
    # (not v${PROJECT_VERSION}, which is shared by every nightly).
    include(cmake/MatterLeastWindowsInstallIdentity.cmake)
    matterleast_resolve_windows_install_identity(
      "${PROJECT_VERSION}" "${MATTERLEAST_UPDATE_DEFAULT_CHANNEL}")
    file(WRITE "${CMAKE_BINARY_DIR}/matterleast-install-id.txt"
      "${MATTERLEAST_INSTALL_ID}\n")
    message(STATUS "MatterLeast Windows install identity: ${MATTERLEAST_INSTALL_ID}")
    target_compile_definitions(${APPID} PRIVATE
      MATTERLEAST_BUILD_ID="${MATTERLEAST_INSTALL_ID}")
    target_link_libraries(matterleast-widgets PRIVATE matterleast-miniz)
    configure_file(sources/update/win/LauncherVersion.h.in
      "${CMAKE_CURRENT_BINARY_DIR}/LauncherVersion.h" @ONLY)
    add_executable(MatterLeastLauncher WIN32 sources/update/win/launcher.cpp)
    target_include_directories(MatterLeastLauncher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    configure_file(resources/matterleast-launcher.rc.in
      "${CMAKE_CURRENT_BINARY_DIR}/matterleast-launcher.rc" @ONLY)
    target_sources(MatterLeastLauncher PRIVATE
      "${CMAKE_CURRENT_BINARY_DIR}/matterleast-launcher.rc")
    target_link_libraries(MatterLeastLauncher PRIVATE shell32 shlwapi ole32 propsys uuid)
    target_link_libraries(${APPID} PRIVATE shell32 shlwapi ole32 propsys uuid)
    add_executable(MatterLeastUpdater WIN32 sources/update/win/updater.cpp)
    target_link_libraries(MatterLeastUpdater PRIVATE shell32)
    # These standalone GUI helpers use wWinMain (not Qt's entry point).
    if(MINGW)
      target_link_options(MatterLeastLauncher PRIVATE -municode)
      target_link_options(MatterLeastUpdater PRIVATE -municode)
      if(CMAKE_CROSSCOMPILING)
        # The unchanged root launcher must work without DLLs in a version's bin.
        target_link_options(MatterLeastLauncher PRIVATE -static)
        target_link_options(MatterLeastUpdater PRIVATE -static)
      endif()
    endif()
  endif()

endif()

add_subdirectory (tools)

if(BUILD_TESTING)
	add_subdirectory(tests)
	add_subdirectory(tests/plugins)
endif()

target_link_libraries (${APPID} PRIVATE Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Sql Qt${QT_VERSION_MAJOR}::WebSockets Qt${QT_VERSION_MAJOR}::Svg qsourcehighlite)

if(TARGET Qt${QT_VERSION_MAJOR}::DBus)
	target_link_libraries(${APPID} PRIVATE Qt${QT_VERSION_MAJOR}::DBus)
	target_compile_definitions(${APPID} PRIVATE MATTERMOST_QT_FREEDESKTOP_NOTIFICATIONS)
endif()

if(APPLE)
    install(TARGETS "${APPID}" BUNDLE DESTINATION "." COMPONENT Runtime)
    if(MATTERLEAST_QCA_PROVIDER STREQUAL "prebuilt-qca3")
        # Stage QCA under its Mach-O install name before macdeployqt resolves
        # the consumers. The SDK ZIP may contain symlinks or dereferenced aliases.
        set_property(TARGET "${APPID}" APPEND PROPERTY INSTALL_RPATH "@executable_path/../Frameworks")
        install(PROGRAMS
            "${MATTERLEAST_QCA_SDK_ROOT}/lib/libqca3-qt6.${_qca_sdk_version}.dylib"
            DESTINATION "${PRODUCT_NAME}.app/Contents/Frameworks"
            RENAME "libqca3-qt6.3.dylib" COMPONENT Runtime)
        # QtNetwork discovers these versioned libraries in Contents/Frameworks.
        # The QCA provider links the same files; do not ship the unused SASL module.
        install(PROGRAMS
            "${MATTERLEAST_QCA_SDK_ROOT}/lib/libcrypto.3.dylib"
            "${MATTERLEAST_QCA_SDK_ROOT}/lib/libssl.3.dylib"
            DESTINATION "${PRODUCT_NAME}.app/Contents/Frameworks" COMPONENT Runtime)
        install(PROGRAMS "${MATTERLEAST_QCA_SDK_ROOT}/lib/qca3-qt6/crypto/libqca-ossl.dylib"
            DESTINATION "${PRODUCT_NAME}.app/Contents/PlugIns/crypto" COMPONENT Runtime)
        install(FILES
            "${MATTERLEAST_QCA_SDK_ROOT}/share/licenses/qca3/openssl/OpenSSL-LICENSE.txt"
            "${MATTERLEAST_QCA_SDK_ROOT}/share/licenses/qca3/QCA-COPYING.txt"
            "${MATTERLEAST_QCA_SDK_ROOT}/share/licenses/qca3/QCA-Source.txt"
            DESTINATION "${PRODUCT_NAME}.app/Contents/Resources/licenses" COMPONENT Runtime)
    endif()
elseif(NOT ANDROID)
	include(GNUInstallDirs)
	install(TARGETS "${APPID}"
		RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
		COMPONENT Runtime)
endif()

# Qt's deployment API runs windeployqt at install/package time and copies the
# Qt runtime, plugins and the MSVC runtime into CPack's staging tree. Keeping
# deployment in the install rules means a normal `cmake --install` and the
# Windows installer contain the same runtime payload.
if(WIN32 AND QT_VERSION_MAJOR EQUAL 6 AND NOT CMAKE_CROSSCOMPILING)
    option(MATTERLEAST_COMPACT_MSVC_RUNTIME "Package app-local MSVC runtime for x64 desktop releases" OFF)
    set(_ml_deploy_options "")
    if(MATTERLEAST_COMPACT_MSVC_RUNTIME)
      if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR Qt6Core_VERSION VERSION_LESS 6.12)
        message(FATAL_ERROR "Compact Windows deployment requires x64 MSVC and Qt 6.12+")
      endif()
      # The launcher lives outside the version directory. The updater can
      # also run away from bin, so neither helper may depend on its CRT DLLs.
      set_target_properties(MatterLeastLauncher MatterLeastUpdater PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" _ml_redist)
      file(GLOB _ml_crt "${_ml_redist}/x64/Microsoft.VC*.CRT/*.dll")
      if(NOT _ml_redist OR NOT _ml_crt)
        message(FATAL_ERROR "Missing x64 CRT in VCToolsRedistDir. Use the MSVC developer environment.")
      endif()
      install(FILES ${_ml_crt} DESTINATION bin COMPONENT Runtime)
      target_link_options(${APPID} PRIVATE "/MAP:${CMAKE_CURRENT_BINARY_DIR}/matterleast.map")
      set(_ml_deploy_options NO_COMPILER_RUNTIME DEPLOY_TOOL_OPTIONS
        --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler)
    endif()
	qt_generate_deploy_app_script(
		TARGET "${APPID}"
		OUTPUT_SCRIPT qt_deploy_script
		${_ml_deploy_options}
		NO_TRANSLATIONS
		NO_UNSUPPORTED_PLATFORM_ERROR
	)
	install(SCRIPT "${qt_deploy_script}" COMPONENT Runtime)
endif()

if(WIN32)
  # Native CNG wincrypto has no external OpenSSL DLL dependencies.
  install(TARGETS MatterLeastLauncher RUNTIME DESTINATION "." COMPONENT Runtime)
  install(TARGETS MatterLeastUpdater RUNTIME DESTINATION "bin" COMPONENT Runtime)
  if(CMAKE_CROSSCOMPILING)
    if(NOT MINGW OR NOT QT_VERSION_MAJOR EQUAL 6 OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
      message(FATAL_ERROR "Windows cross deployment requires the Qt 6 MinGW x86-64 SDK")
    endif()
    find_program(_ml_deploy_python NAMES python3 REQUIRED)
    find_program(_ml_deploy_objdump NAMES x86_64-w64-mingw32-objdump REQUIRED)
    get_filename_component(_ml_cross_qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)
    configure_file(cmake/WindowsCrossDeploy.cmake.in
      "${CMAKE_CURRENT_BINARY_DIR}/WindowsCrossDeploy.cmake" @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/WindowsCrossDeploy.cmake" COMPONENT Runtime)
  endif()
  configure_file(cmake/WindowsVersionedInstall.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/WindowsVersionedInstall.cmake" @ONLY)
  install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/WindowsVersionedInstall.cmake"
    COMPONENT Runtime)
endif()

if(UNIX AND NOT APPLE)
	install(FILES "img/MatterLeast.svg"
		DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/scalable/apps"
		RENAME "${DESKTOP_ID}.svg"
		COMPONENT Runtime)

	configure_file(
		"resources/matterleast.desktop.in"
		"${CMAKE_CURRENT_BINARY_DIR}/${DESKTOP_ID}.desktop"
		@ONLY)
	install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${DESKTOP_ID}.desktop"
		DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications"
		COMPONENT Runtime)

	configure_file(
		"resources/matterleast.appdata.xml.in"
		"${CMAKE_CURRENT_BINARY_DIR}/${DESKTOP_ID}.appdata.xml"
		@ONLY)
	install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${DESKTOP_ID}.appdata.xml"
		DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/metainfo"
		COMPONENT Runtime)
endif()


set(CPACK_PACKAGE_NAME "${APPID}")
set(CPACK_PACKAGE_VENDOR "${PRODUCT_VENDOR}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_PACKAGE_CONTACT "Sergei Ilinykh <rion4ik@gmail.com>")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/COPYING.LESSER")
set(CPACK_PACKAGE_EXECUTABLES "${APPID}" "${PRODUCT_NAME}")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Sergei Ilinykh <rion4ik@gmail.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "net")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_CONFLICTS "mattermost-qt")
if(QT_VERSION_MAJOR EQUAL 6)
	set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6sql6-sqlite")
else()
	set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt5sql5-sqlite")
endif()
# System QCA2 must have the matching crypto plugin at runtime. The QCA
# library dependency is detected by shlibdeps, the provider needs an explicit
# package dependency because it is loaded dynamically.
if(MATTERLEAST_QCA_PROVIDER STREQUAL "system-qca2")
    if(QT_VERSION_MAJOR EQUAL 6)
        string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", libqca-qt6-2, libqca-qt6-plugins")
    else()
        string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", libqca-qt5-2, libqca-qt5-2-plugins")
    endif()
endif()
if(MATTERLEAST_USE_KEYCHAIN AND MATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN)
    if(QT_VERSION_MAJOR EQUAL 6)
        string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", libqt6keychain1")
    else()
        string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", libqt5keychain1")
    endif()
endif()
if(MATTERLEAST_DEBIAN_EXTRA_DEPENDS)
	string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", ${MATTERLEAST_DEBIAN_EXTRA_DEPENDS}")
endif()
# Native Linux SDK packages contain only the public header-only API.
# Keep Runtime and Development separate even when Calls is disabled.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CPACK_DEB_COMPONENT_INSTALL ON)
    set(CPACK_RPM_COMPONENT_INSTALL ON)
    set(CPACK_COMPONENTS_GROUPING IGNORE)
    set(CPACK_COMPONENTS_ALL Runtime Development)
    set(CPACK_DEBIAN_RUNTIME_PACKAGE_NAME "matterleast")
    set(CPACK_DEBIAN_RUNTIME_PACKAGE_DEPENDS "${CPACK_DEBIAN_PACKAGE_DEPENDS}")
    set(CPACK_DEBIAN_RUNTIME_PACKAGE_SHLIBDEPS ON)
    # Optional desktop integration, not a hard dependency or forced style.
    if(QT_VERSION_MAJOR EQUAL 6)
        set(CPACK_DEBIAN_RUNTIME_PACKAGE_RECOMMENDS "adwaita-qt6, qt6-gtk-platformtheme, qt6-wayland")
    else()
        set(CPACK_DEBIAN_RUNTIME_PACKAGE_RECOMMENDS "adwaita-qt, qt5-gtk-platformtheme, qtwayland5")
    endif()
    set(CPACK_DEBIAN_RUNTIME_PACKAGE_CONFLICTS "mattermost-qt")
    set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_NAME "matterleast-dev")
    set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_SECTION "libdevel")
    set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_SHLIBDEPS OFF)
    # Previous runtime packages shipped these headers and CMake exports.
    set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_REPLACES "matterleast (<= ${PROJECT_VERSION})")
    set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_CONFLICTS "")
    if(QT_VERSION_MAJOR EQUAL 6)
        set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_DEPENDS "qt6-base-dev")
    else()
        set(CPACK_DEBIAN_DEVELOPMENT_PACKAGE_DEPENDS "qtbase5-dev")
    endif()
endif()
# The Calls module is packaged separately so its GStreamer dependencies
# do not leak into the ordinary runtime or the header-only SDK.
if(MATTERLEAST_BUILD_CALLS_GSTREAMER)
    list(APPEND CPACK_COMPONENTS_ALL Calls)
    list(APPEND runtime_suggests matterleast-calls-gstreamer)
    set(CPACK_DEBIAN_CALLS_PACKAGE_NAME "matterleast-calls-gstreamer")
    set(CPACK_DEBIAN_CALLS_PACKAGE_SECTION "net")
    # CPack auto-detects ELF dependencies once the MODULE library is properly
    # assigned to the Calls LIBRARY component. Keep explicit >=1.24 runtime
    # bounds and the registry-loaded GStreamer elements as well: those are
    # not guaranteed to be represented by direct ELF DT_NEEDED entries.
    set(CPACK_DEBIAN_CALLS_PACKAGE_DEPENDS
        "matterleast (= ${PROJECT_VERSION}), libgstreamer1.0-0 (>= 1.24), libgstreamer-plugins-base1.0-0 (>= 1.24), libgstreamer-plugins-bad1.0-0 (>= 1.24), gstreamer1.0-plugins-base, gstreamer1.0-plugins-good, gstreamer1.0-plugins-bad, gstreamer1.0-nice")
    set(CPACK_DEBIAN_CALLS_PACKAGE_SHLIBDEPS ON)
    # Registry-loaded Wayland screen source; audio and X11 can work without it.
    set(CPACK_DEBIAN_CALLS_PACKAGE_RECOMMENDS "gstreamer1.0-pipewire, xdg-desktop-portal")
endif()
if(MATTERLEAST_BUILD_AD_OPENLDAP)
    list(APPEND CPACK_COMPONENTS_ALL Directory)
    list(APPEND runtime_suggests matterleast-ad-openldap)
    set(CPACK_DEBIAN_DIRECTORY_PACKAGE_NAME "matterleast-ad-openldap")
    set(CPACK_DEBIAN_DIRECTORY_PACKAGE_SECTION "net")
    set(CPACK_DEBIAN_DIRECTORY_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_DIRECTORY_PACKAGE_DEPENDS "matterleast (= ${PROJECT_VERSION}), libsasl2-modules-gssapi-mit")
    set(CPACK_RPM_DIRECTORY_PACKAGE_NAME "matterleast-ad-openldap")
    set(CPACK_RPM_DIRECTORY_PACKAGE_REQUIRES "matterleast = ${PROJECT_VERSION}, cyrus-sasl-gssapi")
endif()
list(JOIN runtime_suggests ", " CPACK_DEBIAN_RUNTIME_PACKAGE_SUGGESTS)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_AUTOREQPROV ON)
set(CPACK_RPM_PACKAGE_LICENSE "LGPL-3.0-or-later")
if(QT_VERSION_MAJOR EQUAL 6)
	set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtsvg")
else()
	set(CPACK_RPM_PACKAGE_REQUIRES "qt5-qtsvg")
endif()
if(MATTERLEAST_QCA_PROVIDER STREQUAL "system-qca2")
    if(QT_VERSION_MAJOR EQUAL 6)
        string(APPEND CPACK_RPM_PACKAGE_REQUIRES ", qca-qt6, qca-qt6-ossl")
    else()
        string(APPEND CPACK_RPM_PACKAGE_REQUIRES ", qca-qt5, qca-qt5-ossl")
    endif()
endif()

if(MATTERLEAST_USE_KEYCHAIN AND MATTERLEAST_REQUIRE_SYSTEM_KEYCHAIN)
    if(QT_VERSION_MAJOR EQUAL 6)
        string(APPEND CPACK_RPM_PACKAGE_REQUIRES ", qtkeychain-qt6")
    else()
        string(APPEND CPACK_RPM_PACKAGE_REQUIRES ", qtkeychain-qt5")
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CPACK_RPM_RUNTIME_PACKAGE_NAME "matterleast")
    set(CPACK_RPM_RUNTIME_PACKAGE_REQUIRES "${CPACK_RPM_PACKAGE_REQUIRES}")
    if(QT_VERSION_MAJOR EQUAL 6)
        set(CPACK_RPM_RUNTIME_PACKAGE_RECOMMENDS "adwaita-qt6, qt6-qtwayland")
    else()
        set(CPACK_RPM_RUNTIME_PACKAGE_RECOMMENDS "adwaita-qt5, qt5-qtwayland")
    endif()
    set(CPACK_RPM_DEVELOPMENT_PACKAGE_NAME "matterleast-devel")
    if(QT_VERSION_MAJOR EQUAL 6)
        set(CPACK_RPM_DEVELOPMENT_PACKAGE_REQUIRES "qt6-qtbase-devel")
    else()
        set(CPACK_RPM_DEVELOPMENT_PACKAGE_REQUIRES "qt5-qtbase-devel")
    endif()
    if(MATTERLEAST_BUILD_CALLS_GSTREAMER)
        set(CPACK_RPM_CALLS_PACKAGE_NAME "matterleast-calls-gstreamer")
        set(CPACK_RPM_CALLS_PACKAGE_REQUIRES
            "matterleast = ${PROJECT_VERSION}, gstreamer1 >= 1.24, gstreamer1-plugins-base >= 1.24, gstreamer1-plugins-good, gstreamer1-plugins-bad-free >= 1.24, libnice-gstreamer1")
    endif()
endif()

if(WIN32)
	set(CPACK_PACKAGE_INSTALL_DIRECTORY "${PRODUCT_NAME}")
    # Native updater needs a writable per-user install root outside any
    # OneDrive-redirected Documents folder. Stock CPack NSIS .onInit ignores
    # INSTALL_ROOT for JustMe; generate a corrected CMake-matched template.
    set(CPACK_NSIS_INSTALL_ROOT "$LOCALAPPDATA\\\\Programs")
    include(cmake/MatterLeastPerUserNsis.cmake)
    set(_matterleast_nsis_templates "${CMAKE_BINARY_DIR}/cpack-per-user")
    matterleast_prepare_per_user_nsis_template("${_matterleast_nsis_templates}")
    set(CPACK_MODULE_PATH "${_matterleast_nsis_templates}")
    # SDK files remain available but unchecked in typical installs.
    set(CPACK_COMPONENT_DEVELOPMENT_DISABLED TRUE)
	set(CPACK_NSIS_DISPLAY_NAME "${PRODUCT_NAME}")
	set(CPACK_NSIS_PACKAGE_NAME "${PRODUCT_NAME}")
	set(CPACK_NSIS_MUI_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/matterleast.ico")
	set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/matterleast.ico")
	set(CPACK_NSIS_INSTALLED_ICON_NAME "MatterLeastLauncher.exe")
    set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
    set(CPACK_PACKAGE_EXECUTABLES "MatterLeastLauncher" "MatterLeast")
	set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
	set(CPACK_NSIS_HELP_LINK "${PROJECT_HOMEPAGE_URL}/issues")
	set(CPACK_NSIS_URL_INFO_ABOUT "${PROJECT_HOMEPAGE_URL}")
	set(CPACK_NSIS_CONTACT "${CPACK_PACKAGE_CONTACT}")
	set(CPACK_NSIS_BRANDING_TEXT "${PRODUCT_NAME} ${PROJECT_VERSION}")
	set(CPACK_NSIS_MANIFEST_DPI_AWARE ON)

	# Component-aware CPack NSIS packaging replaces CPACK_NSIS_DEFINES with
	# generated component macros. Keep installer VERSIONINFO in a template slot
	# that cmCPackNSISGenerator only fills when the project has not supplied it.
	# CPack serializes this value through CPackConfig.cmake before substituting it
	# into project.nsi, so quotes required by NSIS need to survive one extra layer.
	string(ASCII 92 34 MATTERLEAST_NSIS_QUOTE)
	# makensis on non-Windows hosts cannot measure/trim branding text.
	set(_ml_nsis_branding_trim "")
	if(CMAKE_HOST_WIN32)
		set(_ml_nsis_branding_trim "/TRIMLEFT ")
	endif()
	string(CONCAT CPACK_NSIS_BRANDING_TEXT_CODE
		"BrandingText ${_ml_nsis_branding_trim}${MATTERLEAST_NSIS_QUOTE}${PRODUCT_NAME} ${PROJECT_VERSION}${MATTERLEAST_NSIS_QUOTE}\n"
		"VIProductVersion ${MATTERLEAST_WINDOWS_FILE_VERSION}\n"
		"VIFileVersion ${MATTERLEAST_WINDOWS_FILE_VERSION}\n"
		"VIAddVersionKey /LANG=1033 ${MATTERLEAST_NSIS_QUOTE}ProductName${MATTERLEAST_NSIS_QUOTE} ${MATTERLEAST_NSIS_QUOTE}${PRODUCT_NAME}${MATTERLEAST_NSIS_QUOTE}\n"
		"VIAddVersionKey /LANG=1033 ${MATTERLEAST_NSIS_QUOTE}ProductVersion${MATTERLEAST_NSIS_QUOTE} ${MATTERLEAST_NSIS_QUOTE}${PROJECT_VERSION}${MATTERLEAST_NSIS_QUOTE}\n"
		"VIAddVersionKey /LANG=1033 ${MATTERLEAST_NSIS_QUOTE}CompanyName${MATTERLEAST_NSIS_QUOTE} ${MATTERLEAST_NSIS_QUOTE}${PRODUCT_VENDOR}${MATTERLEAST_NSIS_QUOTE}\n"
		"VIAddVersionKey /LANG=1033 ${MATTERLEAST_NSIS_QUOTE}FileDescription${MATTERLEAST_NSIS_QUOTE} ${MATTERLEAST_NSIS_QUOTE}${PRODUCT_NAME} Installer${MATTERLEAST_NSIS_QUOTE}\n"
		"VIAddVersionKey /LANG=1033 ${MATTERLEAST_NSIS_QUOTE}FileVersion${MATTERLEAST_NSIS_QUOTE} ${MATTERLEAST_NSIS_QUOTE}${PROJECT_VERSION}${MATTERLEAST_NSIS_QUOTE}\n"
	)
endif()

include(CPack)
