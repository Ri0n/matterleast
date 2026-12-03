# SPDX-License-Identifier: MIT

target_sources(matterleast-models PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/NavigationSnapshotMigration.cpp")

if(TARGET matterleast-core)
    target_sources(matterleast-core PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/MigrationManager.cpp")
endif()
