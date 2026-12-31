# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.24)
project(UpdateSmoke LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
get_filename_component(ROOT "../.." ABSOLUTE)
set(SRC "${ROOT}/sources")
find_package(Qt6 REQUIRED COMPONENTS Core Network Gui)
if(APPLE)
    # Use the same pinned static QCA + native provider as the signing smoke.
    include(FetchContent)
    file(READ "${ROOT}/dependencies.lock.json" lock)
    string(JSON revision GET "${lock}" qca commit)
    string(JSON tag GET "${lock}" qca tag)
    set(QCA_VERSION "${tag}" CACHE STRING "" FORCE)
    set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen TRUE)
    foreach(flag BUILD_TESTS BUILD_TOOLS BUILD_SHARED_LIBS LOAD_SHARED_PLUGINS)
        set(${flag} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(DEVELOPER_MODE ON CACHE BOOL "" FORCE)
    set(BUILD_WITH_QT6 ON CACHE BOOL "" FORCE)
    set(BUILD_PLUGINS "ossl" CACHE STRING "" FORCE)
    foreach(candidate android botan cyrus-sasl gcrypt gnupg logger nss ossl pkcs11 softstore wincrypto)
        if(candidate STREQUAL "ossl")
            set(WITH_${candidate}_PLUGIN yes CACHE STRING "" FORCE)
        else()
            set(WITH_${candidate}_PLUGIN no CACHE STRING "" FORCE)
        endif()
    endforeach()
    FetchContent_Declare(smoke_qca URL "https://codeload.github.com/psi-im/qca/tar.gz/${revision}"
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(smoke_qca)
    target_include_directories(qca3-qt6 PUBLIC "$<BUILD_INTERFACE:${smoke_qca_SOURCE_DIR}/include/QtCrypto>"
        "$<BUILD_INTERFACE:${smoke_qca_BINARY_DIR}>" "$<BUILD_INTERFACE:${CMAKE_BINARY_DIR}>")
    target_include_directories(qca-ossl PRIVATE "${smoke_qca_BINARY_DIR}")

endif()

set(MATTERLEAST_UPDATE_CHECKS_COMPILED 1)
set(MATTERLEAST_UPDATE_SIGNATURE_REQUIRED 1)
set(MATTERLEAST_UPDATE_DEFAULT_CHANNEL stable)
set(_matterleast_stable_url "https://127.0.0.1:18443/feed.json")
file(READ "${FIXTURE}/signing.pub" MATTERLEAST_UPDATE_PUBLIC_KEY_PEM)
configure_file("${SRC}/update/UpdateTrustConfig.h.in" UpdateTrustConfig.h @ONLY)
qt_add_executable(probe MANUAL_FINALIZATION Probe.cpp
    "${SRC}/options/MLOptions.cpp" "${SRC}/options/StorageProfile.cpp"
    "${SRC}/crypto/RsaSha256Verifier.cpp"
    "${SRC}/update/UpdateTransfer.cpp" "${SRC}/update/UpdateTrustPolicy.cpp")
target_include_directories(probe PRIVATE "${SRC}" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(probe PRIVATE
    PROBE_VERSION="${GENERATION}.0" PROBE_TOKEN="${TOKEN}")
target_link_libraries(probe PRIVATE Qt6::Gui Qt6::Network)
qt_add_resources(probe trust PREFIX "/" BASE "${FIXTURE}" FILES "${FIXTURE}/ca.pem")
if(ANDROID)
    qt_policy(SET QTP0002 NEW)
    target_link_libraries(probe PRIVATE log)
    target_sources(probe PRIVATE "${SRC}/mobile/AndroidUpdates.cpp")
    target_compile_definitions(probe PRIVATE MATTERLEAST_ANDROID_INSTALL_ID="v${GENERATION}.0")
    set(pkg "${CMAKE_CURRENT_BINARY_DIR}/package")
    set(java src/io/github/ri0n/matterleast)
    configure_file("${SRC}/mobile/android-updater/${java}/ApkInstaller.java" "${pkg}/${java}/ApkInstaller.java" COPYONLY)
    configure_file("${SRC}/mobile/android/${java}/RsaSha256Verifier.java" "${pkg}/${java}/RsaSha256Verifier.java" COPYONLY)
    configure_file(ReplacementReceiver.java "${pkg}/src/org/example/updatesmoke/ReplacementReceiver.java" COPYONLY)
    configure_file(AndroidManifest.xml "${pkg}/AndroidManifest.xml" COPYONLY)
    set_target_properties(probe PROPERTIES QT_ANDROID_PACKAGE_SOURCE_DIR "${pkg}"
        QT_ANDROID_PACKAGE_NAME "org.example.updatesmoke"
        QT_ANDROID_VERSION_CODE "${GENERATION}" QT_ANDROID_VERSION_NAME "${GENERATION}.0"
        QT_ANDROID_MIN_SDK_VERSION 28 QT_ANDROID_TARGET_SDK_VERSION 35
        QT_ANDROID_EXTRA_LIBS "${TLS_DIR}/libcrypto_3.so;${TLS_DIR}/libssl_3.so")
elseif(APPLE)
    target_link_libraries(probe PRIVATE Qca3::Qca qca-ossl)
    target_compile_definitions(probe PRIVATE QCA_STATIC MATTERLEAST_STATIC_QCA_OSSL)
    target_sources(probe PRIVATE "${SRC}/crypto/CryptoInitializer.cpp" "${SRC}/update/DesktopUpdateController.cpp"
        "${SRC}/update/mac/MacBundleUpdate.cpp")
    set_target_properties(probe PROPERTIES MACOSX_BUNDLE TRUE OUTPUT_NAME MatterLeast
        MACOSX_BUNDLE_GUI_IDENTIFIER io.github.Ri0n.MatterLeast
        MACOSX_BUNDLE_BUNDLE_NAME MatterLeast MACOSX_BUNDLE_BUNDLE_VERSION "${GENERATION}.0"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${GENERATION}.0")
    add_executable(MatterLeastBundleUpdater "${SRC}/update/mac/BundleUpdater.cpp")
    set_target_properties(MatterLeastBundleUpdater PROPERTIES AUTOMOC OFF)
endif()
qt_finalize_executable(probe)
