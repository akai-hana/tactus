cmake_minimum_required(VERSION 3.16)
project(tactus VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(TACTUS_BUILD_TESTS_DEFAULT ON)
else()
    set(TACTUS_BUILD_TESTS_DEFAULT OFF)
endif()
option(TACTUS_BUILD_TESTS "Build Tactus tests" ${TACTUS_BUILD_TESTS_DEFAULT})

set(TACTUS_SOURCES
    src/tactus.c
    src/tactus_fake.c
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

add_library(tactus STATIC ${TACTUS_SOURCES})
add_library(tactus::tactus ALIAS tactus)
target_compile_features(tactus PUBLIC c_std_11)
set_target_properties(tactus PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(tactus PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
if(MSVC)
    target_compile_options(tactus PRIVATE /W4)
else()
    target_compile_options(tactus PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(TACTUS_PC_LIBS "")
set(TACTUS_CMAKE_DEPS "")
if(WIN32)
    target_compile_definitions(tactus PRIVATE TACTUS_HAS_WIN32=1)
    target_link_libraries(tactus PUBLIC user32)
    set(TACTUS_PC_LIBS "-luser32")
elseif(APPLE)
    target_compile_definitions(tactus PRIVATE TACTUS_HAS_MACOS=1)
    target_link_libraries(tactus PUBLIC
        "-framework IOKit"
        "-framework CoreFoundation"
        "-framework Carbon"
    )
    set(TACTUS_PC_LIBS "-framework IOKit -framework CoreFoundation -framework Carbon")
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
            pkg_check_modules(XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
            if(LIBINPUT_FOUND AND LIBUDEV_FOUND AND XKBCOMMON_FOUND)
                target_sources(tactus PRIVATE src/tactus_wayland.c)
                target_compile_definitions(tactus PRIVATE TACTUS_HAS_WAYLAND=1)
                target_link_libraries(tactus PUBLIC
                    PkgConfig::LIBINPUT
                    PkgConfig::LIBUDEV
                    PkgConfig::XKBCOMMON
                )
                set(TACTUS_BUILT_WAYLAND ON)
                set(TACTUS_PC_LIBS "${TACTUS_PC_LIBS} -linput -ludev -lxkbcommon")
                string(APPEND TACTUS_CMAKE_DEPS
                    "find_dependency(PkgConfig)\n"
                    "pkg_check_modules(LIBINPUT REQUIRED IMPORTED_TARGET libinput>=1.19)\n"
                    "pkg_check_modules(LIBUDEV REQUIRED IMPORTED_TARGET libudev)\n"
                    "pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)\n"
                )
            else()
                message(STATUS "Tactus: libinput/libudev/xkbcommon not found; Wayland backend disabled")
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
endif()
