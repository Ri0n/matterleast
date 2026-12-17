# SPDX-License-Identifier: MIT
# Only host-side tests need the OpenSSL CLI. The application still uses Qt TLS.
find_program(MATTERLEAST_TEST_OPENSSL_EXECUTABLE NAMES openssl
    HINTS "$ENV{ProgramFiles}/Git/usr/bin" "$ENV{ProgramFiles}/OpenSSL-Win64/bin")
if(NOT MATTERLEAST_TEST_OPENSSL_EXECUTABLE)
    message(FATAL_ERROR "OpenSSL CLI is required for bundled CA host tests (or configure with BUILD_TESTING=OFF)")
endif()
set(_ca_fixture_dir "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
file(MAKE_DIRECTORY "${_ca_fixture_dir}")
set(_ca_profile "${_ca_fixture_dir}/openssl.cnf")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/openssl.cnf" "${_ca_profile}" COPYONLY)
# Only the public CA is embedded; issue a fresh leaf at test execution time.
execute_process(
    COMMAND "${MATTERLEAST_TEST_OPENSSL_EXECUTABLE}" req -new -x509 -newkey rsa:2048
        -nodes -sha256 -config "${_ca_profile}" -extensions root
        -subj "/CN=Local TLS fixture CA" -days 3650 -set_serial 1
        -keyout "${_ca_fixture_dir}/ca.key" -out "${_ca_fixture_dir}/ca.pem"
    RESULT_VARIABLE _ca_result ERROR_VARIABLE _ca_error OUTPUT_QUIET)
if(NOT "${_ca_result}" STREQUAL "0")
    message(FATAL_ERROR "Could not generate test CA: ${_ca_error}")
endif()
execute_process(
    COMMAND "${MATTERLEAST_TEST_OPENSSL_EXECUTABLE}" x509
        -in "${_ca_fixture_dir}/ca.pem" -outform DER -out "${_ca_fixture_dir}/ca.der"
    RESULT_VARIABLE _ca_result ERROR_VARIABLE _ca_error OUTPUT_QUIET)
if(NOT "${_ca_result}" STREQUAL "0")
    message(FATAL_ERROR "Could not encode test CA: ${_ca_error}")
endif()
file(READ "${_ca_fixture_dir}/ca.pem" _ca_pem)
file(WRITE "${_ca_fixture_dir}/ca-bundle.pem" "${_ca_pem}${_ca_pem}")

add_executable(bundled-ca-test BundledCaTest.cpp
    "${CMAKE_SOURCE_DIR}/sources/application/BundledCaCertificates.cpp")
target_link_libraries(bundled-ca-test PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network
    Qt${QT_VERSION_MAJOR}::WebSockets Qt${QT_VERSION_MAJOR}::Test)
target_compile_definitions(bundled-ca-test PRIVATE
    "MATTERLEAST_CA_TEST_OPENSSL=\"${MATTERLEAST_TEST_OPENSSL_EXECUTABLE}\""
    "MATTERLEAST_CA_TEST_FIXTURE_DIR=\"${_ca_fixture_dir}\""
    "MATTERLEAST_CA_TEST_PROFILE=\"${_ca_profile}\"")
matterleast_embed_extra_ca(bundled-ca-test "${_ca_fixture_dir}/ca.pem"
    "${_ca_fixture_dir}/ca-bundle.pem" "${_ca_fixture_dir}/ca.der")
add_test(NAME bundled-ca-test COMMAND bundled-ca-test)

add_subdirectory(invalid)
