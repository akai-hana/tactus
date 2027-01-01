cmake_minimum_required(VERSION 3.16)
project(tactus VERSION 3.0.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(TACTUS_BUILD_TESTS_DEFAULT ON)
else()
    set(TACTUS_BUILD_TESTS_DEFAULT OFF)
endif()
option(TACTUS_BUILD_TESTS "Build Tactus tests" ${TACTUS_BUILD_TESTS_DEFAULT})
option(TACTUS_INSTALL_MAN "Install section 3 man pages" ON)
option(TACTUS_BUILD_FUZZ "Build fuzz/edge-case harness" ${TACTUS_BUILD_TESTS_DEFAULT})
option(TACTUS_BUILD_BENCH "Build test-backend benchmark harness" ${TACTUS_BUILD_TESTS_DEFAULT})

option(TACTUS_ENABLE_WIN32 "Build the Windows Raw Input backend" ON)
option(TACTUS_ENABLE_MACOS "Build the macOS IOHID backend" ON)
option(TACTUS_ENABLE_EVDEV "Build the Linux evdev backend" ON)
option(TACTUS_ENABLE_X11 "Build the Linux X11/XInput2 backend" ON)
option(TACTUS_ENABLE_WAYLAND "Build the Linux Wayland/libinput backend" ON)
option(TACTUS_ENABLE_TEST_BACKEND "Build the optional test backend and test seam" OFF)
option(TACTUS_ENABLE_CUSTOM_BACKEND "Enable runtime custom backend registration" ON)

set(TACTUS_SOURCES "")
set(TACTUS_TEST_BACKEND_SOURCE "")
set(TACTUS_PLATFORM_DEFINES "")
set(TACTUS_PLATFORM_LIBS "")
set(TACTUS_PC_LIBS "")
set(TACTUS_PC_CFLAGS "")
set(TACTUS_CMAKE_DEPS "")
set(TACTUS_BUILT_X11 OFF)
set(TACTUS_BUILT_EVDEV OFF)
set(TACTUS_BUILT_WAYLAND OFF)
set(TACTUS_BUILT_WIN32 OFF)
set(TACTUS_BUILT_MACOS OFF)

# Both CMake and Zig consume src/backends.manifest. Adding a backend therefore
# updates sources, defines, feature flags, and platform guard in one place.
set(TACTUS_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/src/backends.manifest")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TACTUS_MANIFEST}")
file(STRINGS "${TACTUS_MANIFEST}" TACTUS_MANIFEST_LINES)
foreach(line IN LISTS TACTUS_MANIFEST_LINES)
    if(line STREQUAL "" OR line MATCHES "^#")
        continue()
    endif()
    if(line MATCHES "^core\\|([^|]+)$")
        list(APPEND TACTUS_SOURCES "${CMAKE_MATCH_1}")
        continue()
    endif()
    if(line MATCHES "^optional\\|([^|]*)\\|([^|]+)$")
        if(CMAKE_MATCH_1 STREQUAL "test")
            set(TACTUS_TEST_BACKEND_SOURCE "${CMAKE_MATCH_2}")
        endif()
        continue()
    endif()
    if(line MATCHES "^backend\\|([^|]*)\\|([^|]*)\\|([^|]*)\\|([^|]*)\\|([^|]*)\\|([^|]*)\\|(.*)$")
        set(b_id "${CMAKE_MATCH_1}")
        set(b_source "${CMAKE_MATCH_2}")
        set(b_define "${CMAKE_MATCH_3}")
        set(b_os "${CMAKE_MATCH_4}")
        set(b_zig_os "${CMAKE_MATCH_5}")
        set(b_libs "${CMAKE_MATCH_6}")
        set(b_cond "${CMAKE_MATCH_7}")
        # Inline expansion keeps CMake 3.16 compatibility (no nested function
        # capture of parent variables).
        string(TOUPPER "${b_id}" b_id_upper)
        if(DEFINED TACTUS_ENABLE_${b_id_upper} AND NOT TACTUS_ENABLE_${b_id_upper})
            message(STATUS "Tactus: ${b_id} backend disabled by TACTUS_ENABLE_${b_id_upper}")
            continue()
        endif()
        set(os_ok OFF)
        if(b_os STREQUAL "win32" AND WIN32)
            set(os_ok ON)
        elseif(b_os STREQUAL "macos" AND APPLE)
            set(os_ok ON)
        elseif(b_os STREQUAL "linux" AND UNIX AND NOT APPLE AND
               CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set(os_ok ON)
        elseif(b_os STREQUAL "unix" AND UNIX AND NOT APPLE)
            set(os_ok ON)
        elseif(b_os STREQUAL "any")
            set(os_ok ON)
        endif()
        if(NOT os_ok)
            continue()
        endif()
        set(ok ON)
        set(tok_libs "")
        set(tok_pc "")
        set(tok_deps "")
        set(tok_defs "${b_define}")
        string(REPLACE "," ";" lib_tokens "${b_libs}")
        foreach(token IN LISTS lib_tokens)
            if(token STREQUAL "")
                continue()
            elseif(token STREQUAL "pthread")
                find_package(Threads REQUIRED)
                list(APPEND tok_libs Threads::Threads)
                list(APPEND tok_pc "-lpthread")
                string(APPEND tok_deps "find_dependency(Threads)\n")
            elseif(token STREQUAL "user32" OR token STREQUAL "hid")
                list(APPEND tok_libs "${token}")
                list(APPEND tok_pc "-l${token}")
            elseif(token STREQUAL "x11" OR token STREQUAL "xi")
                find_package(X11 QUIET)
                if(X11_FOUND AND TARGET X11::X11 AND TARGET X11::Xi)
                    list(APPEND tok_libs X11::X11 X11::Xi)
                    list(APPEND tok_pc "-lX11 -lXi")
                    string(APPEND tok_deps "find_dependency(X11)\n")
                else()
                    set(ok OFF)
                endif()
            elseif(token STREQUAL "macos-frameworks")
                list(APPEND tok_libs
                    "-framework IOKit"
                    "-framework CoreFoundation"
                    "-framework Carbon"
                    "-framework CoreServices"
                    "-framework Foundation"
                    "-framework GameController"
                )
                list(APPEND tok_pc
                    "-framework IOKit -framework CoreFoundation -framework Carbon -framework CoreServices -framework Foundation -framework GameController"
                )
            elseif(token STREQUAL "objc")
                list(APPEND tok_libs "-lobjc")
                list(APPEND tok_pc "-lobjc")
            elseif(token MATCHES "^pkg:(.+)$")
                set(spec "${CMAKE_MATCH_1}")
                find_package(PkgConfig QUIET)
                if(NOT PkgConfig_FOUND)
                    set(ok OFF)
                    continue()
                endif()
                string(REGEX REPLACE "[^A-Za-z0-9]" "_" clean_spec "${spec}")
                string(TOUPPER "${clean_spec}" pkg_var)
                pkg_check_modules(${pkg_var} QUIET IMPORTED_TARGET "${spec}")
                if(NOT ${pkg_var}_FOUND)
                    set(ok OFF)
                    continue()
                endif()
                list(APPEND tok_libs "PkgConfig::${pkg_var}")
                if(spec MATCHES "^([^><=]+)")
                    set(pkg_name "${CMAKE_MATCH_1}")
                else()
                    set(pkg_name "${spec}")
                endif()
                if(pkg_name MATCHES "^lib(.+)$")
                    list(APPEND tok_pc "-l${CMAKE_MATCH_1}")
                else()
                    list(APPEND tok_pc "-l${pkg_name}")
                endif()
                string(APPEND tok_deps
                    "find_dependency(PkgConfig)\n"
                    "pkg_check_modules(${pkg_var} REQUIRED IMPORTED_TARGET ${spec})\n"
                )
                set(TACTUS_PKG_VERSION_${pkg_name} "${${pkg_var}_VERSION}")
            endif()
        endforeach()
        if(b_cond)
            string(REPLACE "," ";" cond_tokens "${b_cond}")
            foreach(cond IN LISTS cond_tokens)
                if(cond STREQUAL "")
                    continue()
                endif()
                string(REPLACE ":" ";" cond_parts "${cond}")
                list(GET cond_parts 0 version_spec)
                list(GET cond_parts 1 def)
                if(version_spec MATCHES "^([^><=]+)>=([0-9.]+)$")
                    set(c_pkg "${CMAKE_MATCH_1}")
                    set(c_ver "${CMAKE_MATCH_2}")
                    if(DEFINED TACTUS_PKG_VERSION_${c_pkg} AND
                       TACTUS_PKG_VERSION_${c_pkg} VERSION_GREATER_EQUAL "${c_ver}")
                        list(APPEND tok_defs ${def})
                    endif()
                endif()
            endforeach()
        endif()
        if(NOT ok)
            message(STATUS "Tactus: dependencies missing; ${b_id} backend disabled")
            continue()
        endif()
        set(TACTUS_BUILT_${b_id_upper} ON)
        string(REPLACE "," ";" b_sources "${b_source}")
        foreach(b_source_file IN LISTS b_sources)
            if(NOT b_source_file STREQUAL "")
                list(APPEND TACTUS_SOURCES "${b_source_file}")
            endif()
        endforeach()
        list(APPEND TACTUS_PLATFORM_DEFINES ${tok_defs})
        list(APPEND TACTUS_PLATFORM_LIBS ${tok_libs})
        foreach(pc_part IN LISTS tok_pc)
            set(TACTUS_PC_LIBS "${TACTUS_PC_LIBS} ${pc_part}")
        endforeach()
        string(APPEND TACTUS_CMAKE_DEPS "${tok_deps}")
    endif()
endforeach()

# Remove duplicate platform definitions/tokens while preserving order.
if(TACTUS_PLATFORM_DEFINES)
    list(REMOVE_DUPLICATES TACTUS_PLATFORM_DEFINES)
endif()
if(TACTUS_PC_LIBS)
    string(STRIP "${TACTUS_PC_LIBS}" TACTUS_PC_LIBS)
endif()

if(TACTUS_ENABLE_TEST_BACKEND AND TACTUS_TEST_BACKEND_SOURCE)
    list(APPEND TACTUS_SOURCES "${TACTUS_TEST_BACKEND_SOURCE}")
endif()
if(TACTUS_ENABLE_CUSTOM_BACKEND)
    list(APPEND TACTUS_PLATFORM_DEFINES TACTUS_ENABLE_CUSTOM_BACKEND=1)
endif()

if(BUILD_SHARED_LIBS)
    set(TACTUS_PC_CFLAGS "-DTACT_SHARED=1")
endif()

function(tactus_apply_target_settings target)
    target_compile_features(${target} PUBLIC c_std_11)
    set_target_properties(${target} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES
    )
    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    if(MSVC)
        target_compile_options(${target} PUBLIC
            $<$<COMPILE_LANGUAGE:C>:/std:c11>
            $<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

add_library(tactus ${TACTUS_SOURCES})
add_library(tactus::tactus ALIAS tactus)
tactus_apply_target_settings(tactus)
set_target_properties(tactus PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
target_compile_definitions(tactus PRIVATE
    TACT_BUILDING_LIBRARY=1
    ${TACTUS_PLATFORM_DEFINES}
)
if(TACTUS_ENABLE_TEST_BACKEND)
    target_compile_definitions(tactus PRIVATE TACTUS_ENABLE_TEST_BACKEND=1)
endif()
if(BUILD_SHARED_LIBS)
    target_compile_definitions(tactus PUBLIC TACT_SHARED=1)
endif()
target_link_libraries(tactus PUBLIC ${TACTUS_PLATFORM_LIBS})

if(TACTUS_BUILD_TESTS OR TACTUS_BUILD_FUZZ OR TACTUS_BUILD_BENCH)
    # Tests and harnesses exercise internal contracts and test-only clock
    # hooks, so they link a non-installed static library rather than the
    # installed production shared library.
    set(TACTUS_TESTLIB_SOURCES ${TACTUS_SOURCES})
    if(TACTUS_TEST_BACKEND_SOURCE AND NOT TACTUS_ENABLE_TEST_BACKEND)
        list(APPEND TACTUS_TESTLIB_SOURCES "${TACTUS_TEST_BACKEND_SOURCE}")
    endif()
    add_library(tactus_testlib STATIC ${TACTUS_TESTLIB_SOURCES})
    tactus_apply_target_settings(tactus_testlib)
    target_compile_definitions(tactus_testlib PRIVATE
        TACT_BUILDING_LIBRARY=1
        TACTUS_ENABLE_TEST_HOOKS=1
        TACTUS_ENABLE_TEST_BACKEND=1
        ${TACTUS_PLATFORM_DEFINES}
    )
    target_link_libraries(tactus_testlib PUBLIC ${TACTUS_PLATFORM_LIBS})
endif()

if(WIN32)
    set(_tactus_pc_dir "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/pkgconfig")
elseif(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
    set(_tactus_pc_dir "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
else()
    set(_tactus_pc_dir "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/pkgconfig")
endif()
file(RELATIVE_PATH TACTUS_PC_PREFIX_REL "${_tactus_pc_dir}" "${CMAKE_INSTALL_PREFIX}")
string(REGEX REPLACE "/$" "" TACTUS_PC_PREFIX_REL "${TACTUS_PC_PREFIX_REL}")
set(TACTUS_PC_PREFIX "\${pcfiledir}/${TACTUS_PC_PREFIX_REL}")
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
    set(TACTUS_PC_LIBDIR "${CMAKE_INSTALL_LIBDIR}")
else()
    set(TACTUS_PC_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
    set(TACTUS_PC_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}")
else()
    set(TACTUS_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
endif()
configure_file(tactus.pc.in tactus.pc @ONLY)

set(TACTUS_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/tactus")
set(TACTUS_CMAKE_CONFIG "${CMAKE_CURRENT_BINARY_DIR}/tactusConfig.cmake")
set(TACTUS_CMAKE_VERSION "${CMAKE_CURRENT_BINARY_DIR}/tactusConfigVersion.cmake")
configure_package_config_file(
    cmake/tactusConfig.cmake.in
    "${TACTUS_CMAKE_CONFIG}"
    INSTALL_DESTINATION "${TACTUS_CMAKE_INSTALL_DIR}"
)
if(PROJECT_VERSION_MAJOR EQUAL 0)
    set(TACTUS_CMAKE_COMPATIBILITY SameMinorVersion)
else()
    set(TACTUS_CMAKE_COMPATIBILITY SameMajorVersion)
endif()
write_basic_package_version_file(
    "${TACTUS_CMAKE_VERSION}"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY "${TACTUS_CMAKE_COMPATIBILITY}"
)

install(TARGETS tactus EXPORT tactusTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES
    include/tactus.h
    include/tactus_backend.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
if(TACTUS_ENABLE_TEST_BACKEND)
    install(FILES include/tactus_test.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
install(EXPORT tactusTargets
    FILE tactusTargets.cmake
    NAMESPACE tactus::
    DESTINATION "${TACTUS_CMAKE_INSTALL_DIR}"
)
install(FILES
    "${TACTUS_CMAKE_CONFIG}"
    "${TACTUS_CMAKE_VERSION}"
    DESTINATION "${TACTUS_CMAKE_INSTALL_DIR}"
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/tactus.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig"
)
file(GLOB TACTUS_MAN_PAGES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/man/*.3")
if(TACTUS_INSTALL_MAN AND TACTUS_MAN_PAGES)
    install(FILES ${TACTUS_MAN_PAGES}
        DESTINATION "${CMAKE_INSTALL_MANDIR}/man3"
    )
endif()

function(tactus_add_c_executable target)
    cmake_parse_arguments(ARG "PUBLIC;TEST_HOOKS" "" "SOURCES;DEFINITIONS" ${ARGN})
    add_executable(${target} ${ARG_SOURCES})
    if(ARG_PUBLIC)
        target_link_libraries(${target} PRIVATE tactus)
        target_include_directories(${target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include")
    else()
        target_link_libraries(${target} PRIVATE tactus_testlib)
    endif()
    if(ARG_TEST_HOOKS)
        target_compile_definitions(${target} PRIVATE
            TACTUS_ENABLE_TEST_HOOKS=1)
    endif()
    if(ARG_DEFINITIONS)
        target_compile_definitions(${target} PRIVATE ${ARG_DEFINITIONS})
    endif()
    if(NOT MSVC)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

function(tactus_add_c_test target)
    cmake_parse_arguments(ARG "PUBLIC;TEST_HOOKS" "TIMEOUT;TEST_NAME" "SOURCES;DEFINITIONS" ${ARGN})
    set(options "")
    if(ARG_PUBLIC)
        list(APPEND options PUBLIC)
    endif()
    if(ARG_TEST_HOOKS)
        list(APPEND options TEST_HOOKS)
    endif()
    tactus_add_c_executable(${target} ${options}
        SOURCES ${ARG_SOURCES} DEFINITIONS ${ARG_DEFINITIONS})
    if(NOT ARG_TEST_NAME)
        set(ARG_TEST_NAME ${target})
    endif()
    add_test(NAME ${ARG_TEST_NAME} COMMAND ${target})
    if(ARG_TIMEOUT)
        set_tests_properties(${ARG_TEST_NAME} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
    endif()
endfunction()

set(TACTUS_TEST_TACTUS_SOURCES
    tests/test_tactus.c
    tests/test_tactus_core.c
    tests/test_tactus_devices.c
    tests/test_tactus_capture.c
    tests/test_tactus_events.c
    tests/test_tactus_mapping.c
)

if(TACTUS_BUILD_TESTS)
    enable_testing()
    set(test_tactus_definitions)
    if(TACTUS_BUILT_WIN32)
        list(APPEND test_tactus_definitions TACTUS_HAS_WIN32=1)
    endif()
    if(TACTUS_BUILT_X11)
        list(APPEND test_tactus_definitions TACTUS_HAS_X11=1)
    endif()
    if(TACTUS_BUILT_EVDEV)
        list(APPEND test_tactus_definitions TACTUS_HAS_EVDEV=1)
    endif()
    if(TACTUS_BUILT_WAYLAND)
        list(APPEND test_tactus_definitions TACTUS_HAS_WAYLAND=1)
    endif()
    if(TACTUS_BUILT_MACOS)
        list(APPEND test_tactus_definitions TACTUS_HAS_MACOS=1)
    endif()
    tactus_add_c_test(test_tactus TEST_HOOKS
        SOURCES ${TACTUS_TEST_TACTUS_SOURCES}
        DEFINITIONS ${test_tactus_definitions})

    tactus_add_c_test(test_backend_seam TIMEOUT 30
        SOURCES tests/test_backend_seam.c)
    if(TACTUS_ENABLE_CUSTOM_BACKEND)
        tactus_add_c_test(test_custom_backend PUBLIC TIMEOUT 30
            SOURCES tests/test_custom_backend.c)
    endif()

    # Compile every public example against the production API.
    tactus_add_c_executable(example_generic PUBLIC SOURCES examples/generic.c)
    tactus_add_c_executable(example_capture PUBLIC SOURCES examples/capture.c)
    set_property(TARGET example_generic PROPERTY C_STANDARD 11)
    set_property(TARGET example_capture PROPERTY C_STANDARD 11)

    if(TACTUS_BUILT_EVDEV)
        tactus_add_c_test(test_uinput TEST_HOOKS TIMEOUT 30
            SOURCES tests/test_uinput.c
            DEFINITIONS TACTUS_HAS_EVDEV=1)
    endif()
endif()

if(TACTUS_BUILD_FUZZ)
    tactus_add_c_test(fuzz_tactus TEST_HOOKS TIMEOUT 60
        TEST_NAME test_fuzz_smoke SOURCES tests/fuzz_tactus.c)
endif()

if(TACTUS_BUILD_BENCH)
    tactus_add_c_test(bench_tactus TEST_HOOKS TIMEOUT 60
        TEST_NAME test_benchmark SOURCES tests/bench_tactus.c)
endif()

if(TACTUS_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
        add_test(NAME test_header_docs
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_header_docs.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/include"
        )
        add_test(NAME test_capability_matrix
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_capability_matrix.py"
                "${CMAKE_CURRENT_SOURCE_DIR}"
        )
        add_test(NAME test_man_coverage
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_man_coverage.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/include/tactus.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/man"
        )
        if(BUILD_SHARED_LIBS AND UNIX)
            add_test(NAME test_abi_exports
                COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_exports.py"
                    "${CMAKE_CURRENT_SOURCE_DIR}/include/tactus.h"
                    "$<TARGET_FILE:tactus>"
            )
        endif()
    endif()
    find_program(TACTUS_MANDOC_EXECUTABLE mandoc)
    if(TACTUS_MANDOC_EXECUTABLE AND TACTUS_MAN_PAGES)
        add_test(NAME test_man_lint
            COMMAND "${TACTUS_MANDOC_EXECUTABLE}" -Tlint -Werror
                ${TACTUS_MAN_PAGES}
        )
    elseif(NOT TACTUS_MANDOC_EXECUTABLE)
        message(STATUS "Tactus: mandoc not found; man lint test skipped")
    endif()
    if(UNIX)
        add_test(NAME test_install_smoke
            COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tools/install_smoke.sh"
                "${CMAKE_BINARY_DIR}"
                "${CMAKE_BINARY_DIR}/install-smoke-prefix"
                "${CMAKE_CURRENT_SOURCE_DIR}"
        )
        set_tests_properties(test_install_smoke PROPERTIES TIMEOUT 120)
    endif()
endif()
