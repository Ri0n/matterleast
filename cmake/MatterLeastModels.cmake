# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

# First extracted production subset. Keep the sources explicit so the desktop
# target and the QtCore-only test configuration share precisely one implementation.
set(MATTERLEAST_MODEL_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/long-list/LongListCore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/backend/AccountIdentity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/backend/SidebarTeamState.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/channel-tree/SidebarTeamProjection.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/channel-tree/SidebarTeamReconcile.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/channel-tree/SidebarTreeModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/migrations/NavigationSnapshotMigration.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/navigation/ViewNavigationSession.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/workspaces/AccountListModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/workspaces/WorkspaceLayout.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sources/workspaces/WorkspaceTreeModel.cpp"
)
add_library(matterleast-models STATIC ${MATTERLEAST_MODEL_SOURCES})
target_include_directories(matterleast-models PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sources")
target_link_libraries(matterleast-models PUBLIC Qt${QT_VERSION_MAJOR}::Core)
set_target_properties(matterleast-models PROPERTIES AUTOUIC OFF AUTORCC OFF)
