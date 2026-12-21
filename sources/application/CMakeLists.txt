# SPDX-License-Identifier: MIT

file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
if(QT_VERSION_MAJOR LESS 6)
    list(REMOVE_ITEM sources "${CMAKE_CURRENT_SOURCE_DIR}/PostCollectionModel.cpp")
endif()
target_sources(matterleast-core PRIVATE ${sources})
