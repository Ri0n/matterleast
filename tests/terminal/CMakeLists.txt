# SPDX-License-Identifier: MIT
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(terminal-probe TerminalProbe.cpp)
target_link_libraries(terminal-probe PRIVATE matterleast-terminal)
find_package(Qt6 REQUIRED COMPONENTS WebSockets)
add_executable(terminal-stream-fixture StreamFixture.cpp)
target_link_libraries(terminal-stream-fixture PRIVATE Qt6::WebSockets)
add_test(NAME terminal-pty COMMAND Python3::Interpreter
    "${CMAKE_CURRENT_SOURCE_DIR}/pty_test.py" $<TARGET_FILE:terminal-probe> $<TARGET_FILE:matterleast-tui>
    $<TARGET_FILE:terminal-stream-fixture>)
set_tests_properties(terminal-pty PROPERTIES LABELS terminal TIMEOUT 60)

add_executable(storage-profile-test StorageProfileTest.cpp)
target_link_libraries(storage-profile-test PRIVATE matterleast-terminal Qt6::Test)
add_test(NAME terminal-storage COMMAND bash
    "${CMAKE_CURRENT_SOURCE_DIR}/storage_test.sh" $<TARGET_FILE:storage-profile-test>
    $<TARGET_FILE:Python3::Interpreter> $<TARGET_FILE:matterleast-tui>)
set_tests_properties(terminal-storage PROPERTIES LABELS terminal TIMEOUT 90)

add_executable(terminal-layout-test LayoutEditorTest.cpp)
target_link_libraries(terminal-layout-test PRIVATE matterleast-terminal Qt6::Test)
add_test(NAME terminal-layout COMMAND terminal-layout-test)
set_tests_properties(terminal-layout PROPERTIES LABELS terminal)

add_executable(terminal-post-geometry-test PostGeometryTest.cpp)
target_include_directories(terminal-post-geometry-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
add_test(NAME terminal-post-geometry COMMAND terminal-post-geometry-test)
set_tests_properties(terminal-post-geometry PROPERTIES LABELS terminal)
