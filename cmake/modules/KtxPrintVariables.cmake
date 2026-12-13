#[============================================================================
# Copyright 2022, Khronos Group, Inc.
# SPDX-License-Identifier: Apache-2.0
#============================================================================]

#[=======================================================================[.rst:
KtxPrintVariables
-----------------

Function to print the values of a variables in a list.

Avoids warnings for projects that need to support pre- and post-4.5
version of CMake. Calls cmake_language(PRINT_VARIABLES ...) for 4.5+,
cmake_print_variables otherwise.

#]=======================================================================]

if(${CMAKE_VERSION} VERSION_LESS 4.5)
  include(CMakePrintHelpers)
endif()

function(ktx_print_variables)
  # Can't use if(COMMAND ...) because the cmake_language command was added in
  # 3.18 but the PRINT_VARIABLES replacement for cmake_print_variables was
  # only added in 4.5.
  if(${CMAKE_VERSION} VERSION_GREATER_EQUAL 4.5)
    cmake_language(PRINT_VARIABLES NAMED ${ARGV})
  else()
    cmake_print_variables(${ARGV})
  endif()
endfunction()
