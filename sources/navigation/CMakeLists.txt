# SPDX-License-Identifier: MIT

target_sources(matterleast-models PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/ViewNavigationSession.cpp")

if(TARGET matterleast-core)
    target_sources(matterleast-core PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/AppNavigationService.cpp")
endif()

if(TARGET matterleast-widgets)
    target_sources(matterleast-widgets PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelPageHost.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/NavigationUiController.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/VimNavigation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/NavigationUiSession.cpp")
endif()
