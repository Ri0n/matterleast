# Select the Qt-compatible system QCA before considering the vendored fallback.
# QCA 2.3.4 includes the AES-256-GCM Cipher/AuthTag API required by MatterLeast.
set(MATTERLEAST_QCA2_MIN_VERSION "2.3.4")
set(MATTERLEAST_QCA_TARGET "")
set(MATTERLEAST_QCA_PROVIDER "")
option(MATTERLEAST_BUNDLED_QCA
  "Build QCA from the exact dependencies.lock.json commit, even if system QCA exists"
  ${WIN32})

set(MATTERLEAST_QCA_SDK_ROOT "" CACHE PATH "Use the pinned prebuilt macOS QCA SDK")

if(MATTERLEAST_QCA_SDK_ROOT)
  if(NOT APPLE OR ANDROID OR NOT QT_VERSION_MAJOR EQUAL 6 OR MATTERLEAST_BUNDLED_QCA)
    message(FATAL_ERROR "The prebuilt QCA SDK requires Qt 6 on macOS and cannot be combined with MATTERLEAST_BUNDLED_QCA")
  endif()
  file(READ "${MATTERLEAST_QCA_SDK_ROOT}/QT-SDK-VERSION.txt" _qca_sdk_qt_version)
  string(STRIP "${_qca_sdk_qt_version}" _qca_sdk_qt_version)
  if(NOT _qca_sdk_qt_version STREQUAL Qt6Core_VERSION)
    message(FATAL_ERROR "QCA SDK Qt version ${_qca_sdk_qt_version} does not match selected Qt ${Qt6Core_VERSION}")
  endif()
  string(REGEX REPLACE "^v" "" _qca_sdk_version "${MATTERLEAST_QCA_LOCK_TAG}")
  # Never silently use a system package or fetch sources if the SDK is invalid.
  set(Qca3-qt6_DIR "${MATTERLEAST_QCA_SDK_ROOT}/lib/cmake/Qca3-qt6" CACHE PATH "Pinned QCA SDK package" FORCE)
  find_package(Qca3-qt6 "${_qca_sdk_version}" EXACT CONFIG REQUIRED
    PATHS "${Qca3-qt6_DIR}" NO_DEFAULT_PATH)
  if(NOT TARGET Qca3::Qca)
    message(FATAL_ERROR "The pinned QCA SDK does not export Qca3::Qca")
  endif()
  set(MATTERLEAST_QCA_TARGET Qca3::Qca)
  set(MATTERLEAST_QCA_PROVIDER "prebuilt-qca3")
elseif(NOT MATTERLEAST_BUNDLED_QCA)
  find_package(Qca3-qt${QT_VERSION_MAJOR}
    ${MATTERLEAST_QCA_LOCK_MIN_VERSION} CONFIG QUIET)
  if(TARGET Qca3::Qca)
    set(MATTERLEAST_QCA_TARGET Qca3::Qca)
    set(MATTERLEAST_QCA_PROVIDER "system-qca3")
  else()
    find_package(Qca-qt${QT_VERSION_MAJOR}
      ${MATTERLEAST_QCA2_MIN_VERSION} CONFIG QUIET)
    if(TARGET qca-qt${QT_VERSION_MAJOR})
      set(MATTERLEAST_QCA_TARGET qca-qt${QT_VERSION_MAJOR})
      set(MATTERLEAST_QCA_PROVIDER "system-qca2")
    endif()
  endif()
endif()
