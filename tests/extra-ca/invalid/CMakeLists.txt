
add_executable(bundled-ca-invalid-test ../BundledCaInvalidTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/application/BundledCaCertificates.cpp")
target_link_libraries(bundled-ca-invalid-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::Test)
matterleast_embed_extra_ca(bundled-ca-invalid-test "${CMAKE_CURRENT_SOURCE_DIR}/../ca.pem"
    "${CMAKE_CURRENT_SOURCE_DIR}/../invalid.pem")
add_test(NAME bundled-ca-invalid-test COMMAND bundled-ca-invalid-test)
