# SPDX-License-Identifier: MIT

add_library(matterleast-graphics STATIC)
set_target_properties(matterleast-graphics PROPERTIES AUTOUIC OFF AUTORCC OFF)
file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
target_sources(matterleast-graphics PRIVATE ${sources}
    "${CMAKE_CURRENT_SOURCE_DIR}/../chat-area/post/MessageFormatter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../chat-area/post/UserMentionLinkifier.cpp")
target_link_libraries(matterleast-graphics PUBLIC matterleast-core Qt${QT_VERSION_MAJOR}::Gui)
if(TARGET matterleast-widgets)
    target_link_libraries(matterleast-widgets PUBLIC matterleast-graphics)
endif()
