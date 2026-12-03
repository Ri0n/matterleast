# SPDX-License-Identifier: MIT
# These existing protocol/application tests run against the actual shared runtime,
# identically in desktop and runtime-only configurations.
set(_runtime_test_dir "${CMAKE_CURRENT_LIST_DIR}/..")
function(matterleast_add_runtime_test target source)
    add_executable(${target} "${_runtime_test_dir}/${source}")
    target_link_libraries(${target} PRIVATE matterleast-core Qt${QT_VERSION_MAJOR}::Test)
    set_target_properties(${target} PROPERTIES AUTOUIC OFF AUTORCC OFF)
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS "headless-runtime")
endfunction()

matterleast_add_runtime_test(application-startup-test ApplicationStartupTest.cpp)
matterleast_add_runtime_test(http-connector-session-test HttpConnectorSessionTest.cpp)
matterleast_add_runtime_test(websocket-continuity-test WebSocketContinuityTest.cpp)
matterleast_add_runtime_test(websocket-posted-replay-test WebSocketPostedReplayTest.cpp)
matterleast_add_runtime_test(channel-retrieval-response-test ChannelRetrievalResponseTest.cpp)
matterleast_add_runtime_test(outbox-post-source-test OutboxPostSourceTest.cpp)
unset(_runtime_test_dir)

if(QT_VERSION_MAJOR EQUAL 6)
    matterleast_add_runtime_test(mobile-timeline-test MobileTimelineTest.cpp)
    target_sources(mobile-timeline-test PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/../../sources/mobile/MobileTimelineModel.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../../sources/mobile/MobileTimelineModel.h")
endif()
