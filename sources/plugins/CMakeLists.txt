# SPDX-License-Identifier: MIT

target_sources(matterleast-core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/PluginManager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/PluginHost.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/PluginSignature.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/IncomingCalls.cpp")

if(TARGET matterleast-widgets)
    target_sources(matterleast-widgets PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/PluginManagerDesktop.cpp")
endif()
