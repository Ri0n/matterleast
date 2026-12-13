# SPDX-License-Identifier: MIT
# Compile the same catalogs for both frontends. No lupdate during a build:
# source catalogs are maintained separately and never modified by CMake.
function(matterleast_configure_translations target)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS LinguistTools)
    set(_root "${CMAKE_CURRENT_BINARY_DIR}/locale")
    file(GLOB _catalogs CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/translations/matterleast_*.ts")
    set(_qms)
    set(_qrc "<RCC>\n  <qresource prefix=\"/matterleast/locale\">\n")
    set(_external FALSE)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT MATTERLEAST_BUILD_QUICK_FRONTEND)
        set(_external TRUE)
        file(RELATIVE_PATH _locale_from_bin
            "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LOCALEDIR}")
        target_compile_definitions(matterleast-core PRIVATE
            "MATTERLEAST_LOCALE_FROM_BINDIR=\"${_locale_from_bin}\"")
    endif()
    foreach(_ts IN LISTS _catalogs)
        get_filename_component(_stem "${_ts}" NAME_WE)
        string(REGEX REPLACE "^matterleast_" "" _language "${_stem}")
        if(_language STREQUAL "en")
            continue()
        endif()
        set(_relative "${_language}/LC_MESSAGES/matterleast.qm")
        set(_qm "${_root}/${_relative}")
        add_custom_command(OUTPUT "${_qm}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_root}/${_language}/LC_MESSAGES"
            COMMAND Qt${QT_VERSION_MAJOR}::lrelease -nounfinished "${_ts}" -qm "${_qm}"
            DEPENDS "${_ts}" Qt${QT_VERSION_MAJOR}::lrelease
            VERBATIM)
        list(APPEND _qms "${_qm}")
        if(_external)
            install(FILES "${_qm}"
                DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${_language}/LC_MESSAGES"
                COMPONENT Runtime)
        else()
            string(APPEND _qrc "    <file alias=\"${_relative}\">locale/${_relative}</file>\n")
        endif()
    endforeach()
    if(NOT _qms)
        message(FATAL_ERROR "No application translation catalogs found")
    endif()
    add_custom_target(matterleast-translations ALL DEPENDS ${_qms})
    add_dependencies(${target} matterleast-translations)
    if(NOT _external)
        string(APPEND _qrc "  </qresource>\n</RCC>\n")
        set(_qrc_file "${CMAKE_CURRENT_BINARY_DIR}/matterleast_translations.qrc")
        set(_resource_cpp "${CMAKE_CURRENT_BINARY_DIR}/qrc_matterleast_translations.cpp")
        file(GENERATE OUTPUT "${_qrc_file}" CONTENT "${_qrc}")
        add_custom_command(OUTPUT "${_resource_cpp}"
            # Host rcc may support Zstd even when the Android Qt runtime does not.
            COMMAND Qt${QT_VERSION_MAJOR}::rcc -no-compress -name matterleast_translations
                -o "${_resource_cpp}" "${_qrc_file}"
            DEPENDS "${_qrc_file}" ${_qms} Qt${QT_VERSION_MAJOR}::rcc
            VERBATIM)
        set_source_files_properties("${_resource_cpp}" PROPERTIES SKIP_AUTOGEN ON)
        target_sources(${target} PRIVATE "${_resource_cpp}")
    endif()
    if(BUILD_TESTING AND NOT ANDROID)
        add_executable(application-translation-test
            "${CMAKE_SOURCE_DIR}/tests/ApplicationTranslationTest.cpp")
        target_include_directories(application-translation-test PRIVATE "${CMAKE_SOURCE_DIR}/sources")
        target_link_libraries(application-translation-test PRIVATE
            matterleast-core Qt${QT_VERSION_MAJOR}::Test)
        add_dependencies(application-translation-test matterleast-translations)
        if(NOT _external)
            target_sources(application-translation-test PRIVATE "${_resource_cpp}")
        endif()
        add_test(NAME application-translation-test COMMAND application-translation-test)
    endif()
endfunction()
