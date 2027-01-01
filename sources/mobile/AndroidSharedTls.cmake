# SPDX-License-Identifier: MIT
# QCA uses native Android cryptography. Qt Network still needs TLS libraries.
set(MATTERLEAST_ANDROID_OPENSSL_DIR "" CACHE PATH "Override the Android OpenSSL bundle root")
set(_tls_bundle "${MATTERLEAST_ANDROID_OPENSSL_DIR}")
if(NOT _tls_bundle)
    # Qt Creator installs this bundle under the Android SDK.
    foreach(_sdk_root IN ITEMS "${ANDROID_SDK_ROOT}" "$ENV{ANDROID_HOME}" "$ENV{ANDROID_SDK_ROOT}")
        set(_sdk_tls "${_sdk_root}/android_openssl/ssl_3/${_tls_abi}")
        if(_sdk_root AND EXISTS "${_sdk_tls}/libssl_3.so" AND EXISTS "${_sdk_tls}/libcrypto_3.so")
            set(_tls_bundle "${_sdk_root}/android_openssl")
            break()
        endif()
    endforeach()
endif()
if(NOT _tls_bundle)
    include(FetchContent)
    matterleast_load_dependency(android_openssl MATTERLEAST_ANDROID_OPENSSL_LOCK COMMIT_ONLY)
    FetchContent_Declare(matterleast_android_openssl
        URL https://codeload.github.com/KDAB/android_openssl/tar.gz/${MATTERLEAST_ANDROID_OPENSSL_LOCK_COMMIT}
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        # This bundle supplies runtime files only.
        SOURCE_SUBDIR ssl_3/${_tls_abi})
    FetchContent_MakeAvailable(matterleast_android_openssl)
    set(_tls_bundle "${matterleast_android_openssl_SOURCE_DIR}")
endif()
set(_tls_dir "${_tls_bundle}/ssl_3/${_tls_abi}")
if(NOT EXISTS "${_tls_dir}/libssl_3.so" OR NOT EXISTS "${_tls_dir}/libcrypto_3.so")
    message(FATAL_ERROR "Android OpenSSL runtime for ${_tls_abi} was not found in ${_tls_dir}. "
        "Set MATTERLEAST_ANDROID_OPENSSL_DIR to a bundle containing both libssl_3.so and libcrypto_3.so.")
endif()
message(STATUS "MatterLeast Android OpenSSL: ${_tls_dir}")
set_property(TARGET matterleast-mobile APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
    "${_tls_dir}/libcrypto_3.so" "${_tls_dir}/libssl_3.so")
