# SPDX-License-Identifier: MIT

target_sources(matterleast-models PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/AccountIdentity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTeamState.cpp")

if(TARGET matterleast-core)
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
    list(REMOVE_ITEM sources
        "${CMAKE_CURRENT_SOURCE_DIR}/AccountIdentity.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTeamState.cpp")
    target_sources(matterleast-core PRIVATE ${sources})
endif()

if(WIN32 AND TARGET matterleast-core)
    target_link_libraries(matterleast-core PRIVATE wldap32 netapi32 secur32)
endif()
