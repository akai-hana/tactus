cmake_minimum_required(VERSION 3.16)
project(tactus VERSION 0.1.0 LANGUAGES C)

option(TACTUS_BUILD_TESTS "Build Tactus tests" ON)

set(TACTUS_SOURCES
    src/tactus.c
    src/tactus_fake.c
)

if(WIN32)
    list(APPEND TACTUS_SOURCES src/tactus_win32.c)
elseif(UNIX AND NOT APPLE)
    list(APPEND TACTUS_SOURCES src/tactus_x11.c)
endif()

add_library(tactus STATIC ${TACTUS_SOURCES})
target_compile_features(tactus PUBLIC c_std_11)
set_target_properties(tactus PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
)
target_include_directories(tactus PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
if(MSVC)
    target_compile_options(tactus PRIVATE /W4)
else()
    target_compile_options(tactus PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(WIN32)
    target_compile_definitions(tactus PRIVATE TACTUS_HAS_WIN32=1)
    target_link_libraries(tactus PUBLIC user32)
elseif(UNIX AND NOT APPLE)
    find_package(X11 REQUIRED)
    find_package(Threads REQUIRED)
    target_compile_definitions(tactus PRIVATE TACTUS_HAS_X11=1)
    target_include_directories(tactus PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(tactus PUBLIC ${X11_LIBRARIES} ${X11_Xi_LIB} Threads::Threads)
endif()

include(GNUInstallDirs)
install(TARGETS tactus ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/tactus.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(TACTUS_BUILD_TESTS)
    enable_testing()
    add_executable(test_tactus tests/test_tactus.c)
    target_link_libraries(test_tactus PRIVATE tactus)
    if(WIN32)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_WIN32=1)
    elseif(UNIX AND NOT APPLE)
        target_compile_definitions(test_tactus PRIVATE TACTUS_HAS_X11=1)
        target_include_directories(test_tactus PRIVATE ${X11_INCLUDE_DIR})
    endif()
    add_test(NAME test_tactus COMMAND test_tactus)
endif()
