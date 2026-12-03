# SPDX-License-Identifier: MIT

file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(REMOVE_ITEM sources "${CMAKE_CURRENT_SOURCE_DIR}/CryptoInitializer.cpp")
target_sources(matterleast-crypto PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/CryptoInitializer.cpp")
target_sources(matterleast-core PRIVATE ${sources})
