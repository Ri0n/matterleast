# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

file(GLOB SOURCES CONFIGURE_DEPENDS "*.cpp")
add_library(matterleast-linux-network STATIC ${SOURCES})
target_link_libraries(matterleast-linux-network PUBLIC Qt${QT_VERSION_MAJOR}::Core)
set_target_properties(matterleast-linux-network PROPERTIES AUTOUIC OFF AUTORCC OFF)
