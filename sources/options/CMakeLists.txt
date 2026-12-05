# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

file(GLOB SOURCES CONFIGURE_DEPENDS "*.cpp")
add_library(matterleast-settings STATIC ${SOURCES})
target_include_directories(matterleast-settings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(matterleast-settings PUBLIC Qt${QT_VERSION_MAJOR}::Core settings-form)
set_target_properties(matterleast-settings PROPERTIES AUTOUIC OFF AUTORCC OFF)
