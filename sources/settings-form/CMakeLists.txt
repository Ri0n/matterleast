# SPDX-License-Identifier: MIT
add_library(settings-form STATIC SettingsForm.cpp SettingsForm.h)
target_link_libraries(settings-form PUBLIC Qt${QT_VERSION_MAJOR}::Core)
target_include_directories(settings-form PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
set_target_properties(settings-form PROPERTIES AUTOMOC ON AUTOUIC OFF AUTORCC OFF)
