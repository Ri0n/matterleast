# SPDX-License-Identifier: MIT

file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(REMOVE_ITEM sources
    "${CMAKE_CURRENT_SOURCE_DIR}/AccountIdentity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTeamState.cpp")
target_sources(matterleast-core PRIVATE ${sources})
