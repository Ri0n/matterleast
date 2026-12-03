# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

# Shared QtCore model library. Source ownership lives in each subsystem.
add_library(matterleast-models STATIC)
target_sources(matterleast-models PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/sources/chat-area/ImageGridLayout.cpp")
target_include_directories(matterleast-models PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")
target_link_libraries(matterleast-models PUBLIC Qt${QT_VERSION_MAJOR}::Core)
set_target_properties(matterleast-models PROPERTIES AUTOUIC OFF AUTORCC OFF)
