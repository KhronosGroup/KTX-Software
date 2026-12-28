# SPDX-License-Identifier: Apache-2.0
# SPDX-FileCopyrightText: 2026 Pasukalu

# Also usable standalone against a Release installation: set CMAKE_PREFIX_PATH
# to its prefix and build in Debug (with MSVC, try MultiThreadedDLL as well as
# MultiThreadedDebugDLL). Run ctest -C Debug after building.
cmake_minimum_required(VERSION 3.23)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(installed-ktx-consumer LANGUAGES CXX)
    find_package(Ktx CONFIG REQUIRED)
    set(ktx_target KTX::ktx)
    enable_testing()
else()
    set(ktx_target ktx)
endif()

add_library(ktx-consumer-bridge STATIC consumer.cpp)
target_compile_definitions(ktx-consumer-bridge PRIVATE USE_KTX)
target_link_libraries(ktx-consumer-bridge PRIVATE ${ktx_target})

add_executable(ktx-consumer-flags consumer.cpp)
target_link_libraries(ktx-consumer-flags PRIVATE ktx-consumer-bridge)

add_test(NAME ktx-consumer-flags COMMAND ktx-consumer-flags)
if(WIN32)
    set_tests_properties(ktx-consumer-flags PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:${ktx_target}>")
endif()
