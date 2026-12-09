# SPDX-License-Identifier: MIT
add_executable(bundled-ca-test BundledCaTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/application/BundledCaCertificates.cpp")
target_link_libraries(bundled-ca-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network
    Qt${QT_VERSION_MAJOR}::WebSockets Qt${QT_VERSION_MAJOR}::Test)
matterleast_embed_extra_ca(bundled-ca-test "${CMAKE_CURRENT_SOURCE_DIR}/ca.pem"
    "${CMAKE_CURRENT_SOURCE_DIR}/ca-bundle.pem"
    "${CMAKE_CURRENT_SOURCE_DIR}/ca.der")
add_test(NAME bundled-ca-test COMMAND bundled-ca-test)

add_subdirectory(invalid)
