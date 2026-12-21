# SPDX-License-Identifier: MIT

target_sources(matterleast-models PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTeamProjection.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTeamReconcile.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTreeModel.cpp")

if(TARGET matterleast-core)
    target_sources(matterleast-core PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelProjection.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/FollowingNavigation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/SidebarChannelSources.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/SidebarQueueSources.cpp")
endif()

if(TARGET matterleast-widgets)
    target_sources(matterleast-widgets PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/AttentionList.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelItemDelegate.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelQuickList.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTree.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeBackend.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeBranches.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeChannelUpdates.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeDragVisuals.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeMenus.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeNavigation.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeReadState.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeRealtime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeReconcile.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/ChannelTreeTheme.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/SidebarTreeView.cpp")
endif()
