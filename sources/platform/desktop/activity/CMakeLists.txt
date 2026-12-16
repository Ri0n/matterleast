# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

file(GLOB SOURCES CONFIGURE_DEPENDS "*.cpp")
add_library(matterleast-desktop-activity STATIC ${SOURCES})
target_include_directories(matterleast-desktop-activity PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
target_link_libraries(matterleast-desktop-activity PUBLIC Qt${QT_VERSION_MAJOR}::Gui matterleast-core)
set_target_properties(matterleast-desktop-activity PROPERTIES AUTOUIC OFF AUTORCC OFF)

if(WIN32)
  # GetLastInputInfo is exported from user32.dll, not the Qt GUI DLLs.
  target_link_libraries(matterleast-desktop-activity PUBLIC user32)
endif()

# Electron's powerMonitor reads system-wide idle time. XScreenSaver is the
# corresponding desktop-wide mechanism for MatterLeast on native X11.
# Optional for custom/headless/Wayland environments: Qt input monitoring
# remains available even when X11 development files are absent.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(X11 QUIET)
  find_path(MATTERLEAST_XSS_INCLUDE_DIR X11/extensions/scrnsaver.h)
  find_library(MATTERLEAST_XSS_LIBRARY NAMES Xss)
  if(X11_FOUND AND MATTERLEAST_XSS_INCLUDE_DIR AND MATTERLEAST_XSS_LIBRARY)
    target_include_directories(matterleast-desktop-activity PRIVATE
      ${X11_INCLUDE_DIR} ${MATTERLEAST_XSS_INCLUDE_DIR})
    target_link_libraries(matterleast-desktop-activity PUBLIC
      ${X11_LIBRARIES} ${MATTERLEAST_XSS_LIBRARY})
    target_compile_definitions(matterleast-desktop-activity PRIVATE MATTERLEAST_HAVE_XSS)
    message(STATUS "MatterLeast presence: X11 desktop-wide idle monitoring enabled")
  else()
    message(WARNING "MatterLeast presence: no XScreenSaver. Native X11 will only monitor input inside the application. Install X11 and XScreenSaver development packages (e.g. libxss-dev on Debian/Ubuntu or libXScrnSaver-devel on Fedora) and reconfigure to enable global idle monitoring.")
  endif()

  # GNOME/Phosh publish the compositor's idle counter on the session bus.
  if(TARGET Qt${QT_VERSION_MAJOR}::DBus)
    target_link_libraries(matterleast-desktop-activity PRIVATE Qt${QT_VERSION_MAJOR}::DBus)
    target_compile_definitions(matterleast-desktop-activity PRIVATE MATTERLEAST_HAVE_MUTTER_IDLE)
  endif()

  # The Wayland client library is independent of Qt's major version and
  # private QPA API. Generate the small binding at build time, offline.
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(MATTERLEAST_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
  endif()
  find_program(MATTERLEAST_WAYLAND_SCANNER wayland-scanner)
  if(TARGET PkgConfig::MATTERLEAST_WAYLAND_CLIENT AND MATTERLEAST_WAYLAND_SCANNER AND CMAKE_C_COMPILER)
    set(idle_xml "${CMAKE_CURRENT_SOURCE_DIR}/ext-idle-notify-v1.xml")
    set(idle_header "${CMAKE_CURRENT_BINARY_DIR}/ext-idle-notify-v1-client.h")
    set(idle_code "${CMAKE_CURRENT_BINARY_DIR}/ext-idle-notify-v1-protocol.c")
    add_custom_command(OUTPUT "${idle_header}" "${idle_code}"
      COMMAND "${MATTERLEAST_WAYLAND_SCANNER}" client-header "${idle_xml}" "${idle_header}"
      COMMAND "${MATTERLEAST_WAYLAND_SCANNER}" private-code "${idle_xml}" "${idle_code}"
      DEPENDS "${idle_xml}" VERBATIM)
    target_sources(matterleast-desktop-activity PRIVATE "${idle_header}" "${idle_code}")
    target_include_directories(matterleast-desktop-activity PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(matterleast-desktop-activity PRIVATE PkgConfig::MATTERLEAST_WAYLAND_CLIENT)
    target_compile_definitions(matterleast-desktop-activity PRIVATE MATTERLEAST_HAVE_WAYLAND_IDLE)
    message(STATUS "MatterLeast presence: Wayland idle notifications enabled")
  else()
    message(WARNING "MatterLeast presence: no Wayland idle protocol binding. Install the Wayland client development package and wayland-scanner (e.g. libwayland-dev on Debian/Ubuntu or wayland-devel on Fedora), ensure a C compiler is available, and reconfigure. Mutter D-Bus or local Qt input remains available as applicable.")
  endif()
endif()
