# SPDX-License-Identifier: MIT

file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
target_sources(matterleast-widgets PRIVATE ${sources})
