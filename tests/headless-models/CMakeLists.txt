# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh

# Included by the desktop tests and used as a subdirectory by the headless
# configuration. Absolute source paths preserve the existing test names and
# executable locations in both builds.
set(_matterleast_headless_test_source_dir "${CMAKE_CURRENT_LIST_DIR}/..")
function(matterleast_add_headless_model_test target source)
    add_executable(${target} "${_matterleast_headless_test_source_dir}/${source}")
    target_link_libraries(${target} PRIVATE matterleast-models Qt${QT_VERSION_MAJOR}::Test)
    set_target_properties(${target} PROPERTIES AUTOUIC OFF AUTORCC OFF)
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS "headless-models")
endfunction()

matterleast_add_headless_model_test(view-navigation-session-test ViewNavigationSessionTest.cpp)
matterleast_add_headless_model_test(workspace-tree-model-test WorkspaceTreeModelTest.cpp)
matterleast_add_headless_model_test(account-list-model-test AccountListModelTest.cpp)
matterleast_add_headless_model_test(workspace-layout-test WorkspaceLayoutTest.cpp)
matterleast_add_headless_model_test(workspace-account-catalog-test WorkspaceAccountCatalogTest.cpp)
matterleast_add_headless_model_test(navigation-tabs-model-test NavigationTabsModelTest.cpp)

unset(_matterleast_headless_test_source_dir)
