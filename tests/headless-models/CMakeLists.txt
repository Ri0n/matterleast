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

matterleast_add_headless_model_test(long-list-core-test LongListCoreTest.cpp)
matterleast_add_headless_model_test(virtual-list-model-test VirtualListModelTest.cpp)
matterleast_add_headless_model_test(image-grid-layout-test ImageGridLayoutTest.cpp)
matterleast_add_headless_model_test(manual-unread-visibility-gate-test ManualUnreadVisibilityGateTest.cpp)
matterleast_add_headless_model_test(view-navigation-session-test ViewNavigationSessionTest.cpp)
matterleast_add_headless_model_test(workspace-tree-model-test WorkspaceTreeModelTest.cpp)
matterleast_add_headless_model_test(account-list-model-test AccountListModelTest.cpp)
matterleast_add_headless_model_test(workspace-layout-test WorkspaceLayoutTest.cpp)
matterleast_add_headless_model_test(workspace-account-catalog-test WorkspaceAccountCatalogTest.cpp)
matterleast_add_headless_model_test(navigation-tabs-model-test NavigationTabsModelTest.cpp)
matterleast_add_headless_model_test(sidebar-channel-move-policy-test SidebarChannelMovePolicyTest.cpp)
matterleast_add_headless_model_test(sidebar-manual-order-test SidebarManualOrderTest.cpp)
matterleast_add_headless_model_test(sidebar-tree-model-test SidebarTreeModelTest.cpp)

add_executable(ml-options-test "${_matterleast_headless_test_source_dir}/MLOptionsTest.cpp")
target_link_libraries(ml-options-test PRIVATE matterleast-settings Qt${QT_VERSION_MAJOR}::Test)
set_target_properties(ml-options-test PROPERTIES AUTOUIC OFF AUTORCC OFF)
add_test(NAME ml-options-test COMMAND ml-options-test)
set_tests_properties(ml-options-test PROPERTIES LABELS "headless-models")

unset(_matterleast_headless_test_source_dir)
