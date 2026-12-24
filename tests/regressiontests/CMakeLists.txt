# Copyright 2026 The Khronos Group Inc.
# SPDX-License-Identifier: Apache-2.0

add_executable(regressiontests
    regressiontests.cc
    ../tests.cmake
)
set_test_properties(regressiontests)
set_code_sign(regressiontests)

target_compile_features( regressiontests PUBLIC cxx_std_20 )

target_include_directories(
    regressiontests
PRIVATE
    $<TARGET_PROPERTY:ktx,INCLUDE_DIRECTORIES>
    ${CMAKE_CURRENT_SOURCE_DIR}/../../lib/src  # for ktxint.h and gl_format.h
)

target_link_libraries(
    regressiontests
    GTest::gtest
    ktx
)

target_compile_definitions(
    regressiontests
PRIVATE
    $<TARGET_PROPERTY:ktx,INTERFACE_COMPILE_DEFINITIONS>
)

gtest_discover_tests( regressiontests
    TEST_PREFIX regressiontest.
    # With the 5s default we get periodic timeouts on Travis & GitHub CI.
    DISCOVERY_TIMEOUT 20
)
