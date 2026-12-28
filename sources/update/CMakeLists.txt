# SPDX-License-Identifier: MIT

file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
if((NOT WIN32 AND NOT APPLE) OR NOT MATTERLEAST_ENABLE_UPDATE_CHECKS)
    list(REMOVE_ITEM sources "${CMAKE_CURRENT_SOURCE_DIR}/DesktopUpdateController.cpp")
endif()
if(APPLE AND MATTERLEAST_ENABLE_UPDATE_CHECKS)
    list(APPEND sources "${CMAKE_CURRENT_SOURCE_DIR}/mac/MacBundleUpdate.cpp")
endif()
target_sources(matterleast-widgets PRIVATE ${sources})
