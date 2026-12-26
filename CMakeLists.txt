cmake_minimum_required(VERSION 3.16)
project(tactus VERSION 0.3.0 LANGUAGES C)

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
option(TACTUS_BUILD_BENCH "Build fake-backend benchmark harness" ${TACTUS_BUILD_TESTS_DEFAULT})

set(TACTUS_SOURCES
    src/tactus.c
    src/tactus_fake.c
    src/tactus_hid.c
)

set(TACTUS_BUILT_X11 OFF)
set(TACTUS_BUILT_EVDEV OFF)
set(TACTUS_BUILT_WAYLAND OFF)
set(TACTUS_BUILT_WIN32 OFF)
set(TACTUS_BUILT_MACOS OFF)

if(WIN32)
    list(APPEND TACTUS_SOURCES src/tactus_win32.c)
    set(TACTUS_BUILT_WIN32 ON)
elseif(APPLE)
    list(APPEND TACTUS_SOURCES src/tactus_macos.c)
    set(TACTUS_BUILT_MACOS ON)
elseif(UNIX AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # evdev has no external dependency beyond Linux input headers and pthreads.
    list(APPEND TACTUS_SOURCES src/tactus_evdev.c)
    set(TACTUS_BUILT_EVDEV ON)
endif()

add_library(tactus ${TACTUS_SOURCES})
add_library(tactus::tactus ALIAS tactus)
target_compile_features(tactus PUBLIC c_std_11)
set_target_properties(tactus PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
target_compile_definitions(tactus PRIVATE TACTUS_BUILDING_LIBRARY=1)
if(BUILD_SHARED_LIBS)
    target_compile_definitions(tactus PUBLIC TACTUS_SHARED=1)
    if(WIN32)
        set_target_properties(tactus PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
    endif()
endif()
target_include_directories(tactus PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
if(MSVC)
    target_compile_options(tactus PUBLIC
        $<$<COMPILE_LANGUAGE:C>:/std:c11>
        $<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)
    target_compile_options(tactus PRIVATE /W4)
else()
    target_compile_options(tactus PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(TACTUS_PC_LIBS "")
set(TACTUS_PC_CFLAGS "")
if(BUILD_SHARED_LIBS)
    set(TACTUS_PC_CFLAGS "-DTACTUS_SHARED=1")
endif()
set(TACTUS_CMAKE_DEPS "")
if(WIN32)
    target_compile_definitions(tactus PRIVATE TACTUS_HAS_WIN32=1)
    target_link_libraries(tactus PUBLIC user32 hid)
    set(TACTUS_PC_LIBS "-luser32 -lhid")
elseif(APPLE)
    target_compile_definitions(tactus PRIVATE TACTUS_HAS_MACOS=1)
    target_link_libraries(tactus PUBLIC
        "-framework IOKit"
        "-framework CoreFoundation"
        "-framework Carbon"
        "-framework CoreServices"
        "-framework Foundation"
        "-framework GameController"
        "-lobjc"
    )
    set(TACTUS_PC_LIBS "-framework IOKit -framework CoreFoundation -framework Carbon -framework CoreServices -framework Foundation -framework GameController -lobjc")
elseif(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(tactus PUBLIC Threads::Threads)
    set(TACTUS_PC_LIBS "-lpthread")
    string(APPEND TACTUS_CMAKE_DEPS "find_dependency(Threads)\n")
    if(TACTUS_BUILT_EVDEV)
        target_compile_definitions(tactus PRIVATE TACTUS_HAS_EVDEV=1)
    endif()

    find_package(X11 QUIET)
    if(X11_FOUND AND TARGET X11::Xi)
        target_sources(tactus PRIVATE src/tactus_x11.c)
        target_compile_definitions(tactus PRIVATE TACTUS_HAS_X11=1)
        target_link_libraries(tactus PUBLIC X11::X11 X11::Xi)
        set(TACTUS_BUILT_X11 ON)
        set(TACTUS_PC_LIBS "${TACTUS_PC_LIBS} -lX11 -lXi")
        string(APPEND TACTUS_CMAKE_DEPS "find_dependency(X11)\n")
    else()
        message(STATUS "Tactus: X11/Xi not found; X11 backend disabled")
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(LIBINPUT QUIET IMPORTED_TARGET libinput>=1.19)
            pkg_check_modules(LIBUDEV QUIET IMPORTED_TARGET libudev)
            if(LIBINPUT_FOUND AND LIBUDEV_FOUND)
                target_sources(tactus PRIVATE src/tactus_wayland.c)
                target_compile_definitions(tactus PRIVATE TACTUS_HAS_WAYLAND=1)
                if(LIBINPUT_VERSION VERSION_GREATER_EQUAL 1.26)
                    target_compile_definitions(tactus PRIVATE
                        TACTUS_LIBINPUT_HAS_BUSTYPE=1)
                endif()
                target_link_libraries(tactus PUBLIC
                    PkgConfig::LIBINPUT
                    PkgConfig::LIBUDEV
                )
                set(TACTUS_BUILT_WAYLAND ON)
                set(TACTUS_PC_LIBS "${TACTUS_PC_LIBS} -linput -ludev")
                string(APPEND TACTUS_CMAKE_DEPS
                    "find_dependency(PkgConfig)\n"
                    "pkg_check_modules(LIBINPUT REQUIRED IMPORTED_TARGET libinput>=1.19)\n"
                    "pkg_check_modules(LIBUDEV REQUIRED IMPORTED_TARGET libudev)\n"
                )
            else()
                message(STATUS "Tactus: libinput/libudev not found; Wayland backend disabled")
            endif()
        else()
            message(STATUS "Tactus: pkg-config not found; Wayland backend disabled")
        endif()
    endif()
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
install(FILES include/tactus.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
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

if(TACTUS_BUILD_TESTS)
    enable_testing()
    add_executable(test_tactus tests/test_tactus.c)
    target_link_libraries(test_tactus PRIVATE tactus)
    if(TACTUS_BUILT_WIN32)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_WIN32=1)
    endif()
    if(TACTUS_BUILT_X11)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_X11=1)
    endif()
    if(TACTUS_BUILT_EVDEV)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_EVDEV=1)
    endif()
    if(TACTUS_BUILT_WAYLAND)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_WAYLAND=1)
    endif()
    if(TACTUS_BUILT_MACOS)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_MACOS=1)
    endif()
    add_test(NAME test_tactus COMMAND test_tactus)

    if(TACTUS_BUILT_EVDEV)
        add_executable(test_uinput tests/test_uinput.c)
        target_link_libraries(test_uinput PRIVATE tactus)
        target_compile_definitions(test_uinput PRIVATE TACTUS_HAS_EVDEV=1)
        if(NOT MSVC)
            target_compile_options(test_uinput PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME test_uinput COMMAND test_uinput)
        set_tests_properties(test_uinput PROPERTIES TIMEOUT 30)
    endif()
endif()

if(TACTUS_BUILD_FUZZ)
    add_executable(fuzz_tactus tests/fuzz_tactus.c)
    target_link_libraries(fuzz_tactus PRIVATE tactus)
    if(NOT MSVC)
        target_compile_options(fuzz_tactus PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME test_fuzz_smoke COMMAND fuzz_tactus)
    set_tests_properties(test_fuzz_smoke PROPERTIES TIMEOUT 60)
endif()

if(TACTUS_BUILD_BENCH)
    add_executable(bench_tactus tests/bench_tactus.c)
    target_link_libraries(bench_tactus PRIVATE tactus)
    if(NOT MSVC)
        target_compile_options(bench_tactus PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME test_benchmark COMMAND bench_tactus)
    set_tests_properties(test_benchmark PROPERTIES TIMEOUT 60)
endif()

if(TACTUS_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
        add_test(NAME test_man_coverage
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_man_coverage.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/include/tactus.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/man"
        )
    endif()
    find_program(TACTUS_MANDOC_EXECUTABLE mandoc)
    if(TACTUS_MANDOC_EXECUTABLE AND TACTUS_MAN_PAGES)
        add_test(NAME test_man_lint
            COMMAND "${TACTUS_MANDOC_EXECUTABLE}" -T lint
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
