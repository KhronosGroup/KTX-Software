# Copyright 2020-2021 Andreas Atteneder
# SPDX-License-Identifier: Apache-2.0

# gtest based unit-tests

include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.18.0
)

# Building gtest as a shared lib on Windows can cause all sorts of
# extremely-hard-to-debug issues that, for instance, only manifest in certain
# shells (e.g., segfault on Git Bash but nothing on Powershell).
# Just build statically and avoid the headache. N.B. BUILD_SHARED_LIBS OFF
# must be set before FetchContent_MakeAvailable() is called, otherwise it
# will be ignored.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_GMOCK OFF)
set(INSTALL_GTEST OFF)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)
set(BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS_RESET})

function(override_gtest_output_dirs target)
set_target_properties(${target}
    # CMake sets these properties based on ${CMAKE_BINARY_DIR}
    # instead of following the CMAKE_*_OUTPUT_DIRECTORY settings.
    # To avoid creating yet another `bin` directory (and issues with
    # finding the gtest dlls should we decide to build them), override
    # to our global settings.
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
        PDB_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        COMPILE_PDB_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
    )
endfunction()
override_gtest_output_dirs(gtest)
override_gtest_output_dirs(gtest_main)

find_package(Threads)

# This setting is critical when cross compiling and on Apple
# Silicon Macs. By default (MODE POST_BUILD) test discovery
# is done as a post build operation which runs the test
# executable to discover the list of tests as soon as it is
# built. This unsurprisingly fails when cross compiling as
# tests built for the target won't run on the host. It fails
# on Apple Silicon as all executables must be signed. Because
# most generators (Xcode certainly) set up signing as a post
# build operation which runs after the test discovery post
# build the test executable will not be signed.
#
# This setting delays test discovery until a test is run by
# which time the test executable will be signed and will most
# likely be on the intended target. For simplicity use this
# setting on all platforms.
set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)

enable_testing()

set(is_stdformat_unsupported "$<AND:$<CXX_COMPILER_ID:GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,13.0.0>>")

add_subdirectory(streamtests)
add_subdirectory(threadtests)
add_subdirectory(transcodetests)

add_executable( unittests
    "${PROJECT_SOURCE_DIR}/external/dfdutils/dfd2vk.c"
    unittests/image_unittests.cc
    unittests/test_fragment_uri.cc
    unittests/test_string_to_vkformat.cc
    unittests/unittests.cc
    unittests/vkformat_list.inl
    unittests/wthelper.h
    tests.cmake
)
set_test_properties(unittests)
set_code_sign(unittests)

target_compile_features( unittests PUBLIC cxx_std_20 )

target_include_directories(
    unittests
PRIVATE
    $<TARGET_PROPERTY:ktx,INCLUDE_DIRECTORIES>
    ${PROJECT_SOURCE_DIR}/lib/src
    ${PROJECT_SOURCE_DIR}/tools
    ${PROJECT_SOURCE_DIR}/tools/imageio
    loadtests/common
)

target_include_directories(
    unittests
SYSTEM PRIVATE
    ${PROJECT_SOURCE_DIR}/other_include
)

target_link_libraries(
    unittests
    GTest::gtest
    GTest::gtest_main
    ktx
    fmt::fmt
    ${CMAKE_THREAD_LIBS_INIT}
)

if(NOT DEFINED KTX_DIFF_PATH)
    message(FATAL_ERROR "KTX_DIFF_PATH not defined. Needed by texturetests.")
endif()

add_executable( texturetests
    texturetests/texturetests.cc
    unittests/wthelper.h
    tests.cmake
)
set_test_properties(texturetests)
set_code_sign(texturetests)

target_compile_features( texturetests PUBLIC cxx_std_20 )

target_include_directories(
    texturetests
PRIVATE
    $<TARGET_PROPERTY:ktx,INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:objUtil,INTERFACE_INCLUDE_DIRECTORIES>
    ${PROJECT_SOURCE_DIR}/other_include
    ${PROJECT_SOURCE_DIR}/lib/src
    unittests
)

target_link_libraries(
    texturetests
    GTest::gtest
    ktx
    "$<${is_stdformat_unsupported}:fmt::fmt>"
    ${CMAKE_THREAD_LIBS_INIT}
)

gtest_discover_tests(unittests
    TEST_PREFIX unittest.
    # With the 5s default we get periodic timeouts on Travis & GitHub CI.
    DISCOVERY_TIMEOUT 20
)

if(TARGET imageio)
    add_executable( imageiotests
        unittests/exr_unittests.cc
        tests.cmake
    )
    set_test_properties(imageiotests)
    set_code_sign(imageiotests)
    set_target_properties(imageiotests PROPERTIES
        CXX_VISIBILITY_PRESET ${STATIC_APP_LIB_SYMBOL_VISIBILITY}
    )

    target_compile_features( imageiotests PUBLIC cxx_std_20 )

    target_include_directories(
        imageiotests
    PRIVATE
        ${PROJECT_SOURCE_DIR}/tools/imageio
    )

    target_include_directories(
        imageiotests
    SYSTEM PRIVATE
        ${PROJECT_SOURCE_DIR}/external
        ${PROJECT_SOURCE_DIR}/external/dfdutils
        ${PROJECT_SOURCE_DIR}/other_include
    )

    target_link_libraries(
        imageiotests
        GTest::gtest_main
        imageio
        ktx
        basisu_encoder
        objUtil
        fmt::fmt
        ${CMAKE_THREAD_LIBS_INIT}
    )

    gtest_discover_tests(imageiotests
        TEST_PREFIX imageiotest.
        DISCOVERY_TIMEOUT 20
    )
endif()

gtest_discover_tests(texturetests
    TEST_PREFIX texturetest.
    DISCOVERY_TIMEOUT 20
    EXTRA_ARGS "${PROJECT_SOURCE_DIR}/tests/resources/" ${KTX_DIFF_PATH}
)
