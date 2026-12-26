# Copyright 2015-2025 The Khronos Group Inc.
# Copyright 2022-2023 RasterGrid Kft.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.23)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../cmake/modules/")
set( KTX_ROOT_DIR ${CMAKE_CURRENT_LIST_DIR}/.. )
#set( KTX_ROOT_DIR .. )

# N.B. When used before the project() command, PROJECT_IS_TOP_LEVEL will not
# do what you likely at first expect. It will be TRUE if this is included
# in another project.

if(NOT DEFINED KTX_VERSION)
    include(${KTX_ROOT_DIR}/cmake/version.cmake)
endif()

include(${KTX_ROOT_DIR}/cmake/macros.cmake)

project(libktx
    VERSION ${KTX_VERSION}
    DESCRIPTION "Libraries and tools to create and read KTX image texture files."
)

if(APPLE)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR CMAKE_SYSTEM_NAME STREQUAL "tvOS" OR CMAKE_SYSTEM_NAME STREQUAL "visionOS")
        set( APPLE_LOCKED_OS ON )
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR NOT CMAKE_SYSTEM_NAME)
        set( APPLE_MAC_OS ON )

        # Detect macOS multi-architecture universal build.
        list_contains(CMAKE_OSX_ARCHITECTURES "$(ARCHS_STANDARD)" APPLE_MAC_OS_ARCH_STANDARD)

        if(APPLE_MAC_OS_ARCH_STANDARD)
            # Replace the literal $(ARCHS_STANDARD) with the expected values
            # of "arm64;x86_64". Otherwise CMake stores the unexpanded string and 
            # embeds it into $<TARGET_OBJECTS:...> paths; at build time Xcode 
            # expands it to a space-separated arch list (e.g. "arm64 x86_64") which
            # is not a real Objects-normal/<arch> directory, so dependent objects
            # (basisu_encoder, dfdutils) silently drop out of any libktx*.a using 
            # the OBJECT-embedding variant of add_lib_dependencies, and the link of
            # consumers like ktxdiff fails with undefined symbols.
            list(REMOVE_ITEM CMAKE_OSX_ARCHITECTURES "$(ARCHS_STANDARD)")
            list(APPEND CMAKE_OSX_ARCHITECTURES "arm64" "x86_64")
            message(STATUS "CMAKE_OSX_ARCHITECTURES set to '${CMAKE_OSX_ARCHITECTURES}'")
    
            if(CMAKE_GENERATOR STREQUAL "Xcode")
                # This flag adds a custom pre-build command that certifies that the
                # $(ARCHS_STANDARD) matches our expected values.
                # For example, should Apple drop support for x86_64 the substitute
                # value above needs to be updated (depending on target version in 
                # CMAKE_OSX_DEPLOYMENT_TARGET).
                set(ADD_XCODE_MACOS_ARCHS_STANDARD_CHECK ON)
            endif()
        endif()

        list_contains(CMAKE_OSX_ARCHITECTURES "arm64" APPLE_MAC_OS_ARCH_arm64)
        list_contains(CMAKE_OSX_ARCHITECTURES "x86_64" APPLE_MAC_OS_ARCH_x86_64)
        list_contains(CMAKE_OSX_ARCHITECTURES "x86_64h" APPLE_MAC_OS_ARCH_x86_64h)
        list(LENGTH CMAKE_OSX_ARCHITECTURES architecture_count)
        if(architecture_count GREATER 1)
            set(APPLE_MAC_OS_UNIVERSAL ON)
        endif()
    endif()
endif()

if(POLICY CMP0127)
    # cmake_dependent_option() supports full Condition Syntax. Introduced in
    # 3.22. Not all build environments have 3.22+. Set policy to avoid warning.
    # Seems the parens in the match string trigger the warning.
    cmake_policy(SET CMP0127 NEW)
endif()

# Beware of using ktx_print_variables for variables with function
# dependent values, e.g. ARGN and CMAKE_CURRENT_FUNCTION_LIST_DIR.
include(KtxPrintVariables)
include(CMakeDependentOption)

include(${KTX_ROOT_DIR}/cmake/codesign.cmake) # Needs APPLE_*_OS values.
include(${KTX_ROOT_DIR}/cmake/cputypetest.cmake)

include(GNUInstallDirs) # Must be after project.

# OPTIONS

option( LIBKTX_VERSION_READ_ONLY "Build the read only library" OFF)
option( LIBKTX_VERSION_FULL "Build the full library" ON)

option( LIBKTX_FEATURE_KTX1 "Enable KTX 1 support." ON )
# TODO: Remove this option?
option( LIBKTX_FEATURE_KTX2 "Enable KTX 2 support." ON )
option( LIBKTX_FEATURE_VK_UPLOAD "Enable Vulkan texture upload." ON )
option( LIBKTX_FEATURE_GL_UPLOAD "Enable OpenGL texture upload." ON )
option( LIBKTX_FEATURE_ETC_UNPACK "ETC decoding support." ON )

# Intentionally override the BASISU options, only making them visible
# when they are useful.
CMAKE_DEPENDENT_OPTION( LIBKTX_FEATURE_BASISU_SSE
    "Compile with SSE support so applications can choose to use it."
    ON
    "CPU_ARCHITECTURE STREQUAL x86_64 OR APPLE_MAC_OS_ARCH_x86_64 OR APPLE_MAC_OS_ARCH_x86_64h"
    OFF
)
CMAKE_DEPENDENT_OPTION( BASISU_OPENCL
    "Compile with OpenCL support so applications can choose to use it."
    OFF
    "NOT APPLE_LOCKED_OS"
    OFF
)

option( LIBKTX_WERROR "Make all warnings in libktx code into errors." OFF)

CMAKE_DEPENDENT_OPTION( LIBKTX_EMBED_BITCODE
    "Embed bitcode in binaries."
    OFF
    "APPLE"
    OFF
)

CMAKE_DEPENDENT_OPTION( BUILD_SHARED_LIBS
    "Create shared libraries (static otherwise)."
    ON
    "NOT (APPLE_LOCKED_OS OR EMSCRIPTEN)"
    OFF
)

# Used to reset BUILD_SHARED_LIBS after forcing static builds
set( BUILD_SHARED_LIBS_RESET ${BUILD_SHARED_LIBS} )

set( BASISU_SSE ${LIBKTX_FEATURE_BASISU_SSE} )

# Platform specific settings

set(bitness 64)

if(NOT DEFINED CPU_ARCHITECTURE)
    set_target_processor_type(CPU_ARCHITECTURE)
endif()
if (CPU_ARCHITECTURE STREQUAL x86 AND NOT ANDROID)
    message(FATAL_ERROR "This project cannot be built for x86 cpu.")
endif()

# Windows Store Compatibility.
if (${CMAKE_SYSTEM_NAME} STREQUAL "WindowsStore" AND LIBKTX_FEATURE_GL_UPLOAD)
    message(INFO "Disabling OpenGL upload in libktx for Universal Windows Platform.")
    set(LIBKTX_FEATURE_GL_UPLOAD OFF)
endif()

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND NOT ANDROID)
    set(LINUX TRUE)
endif()

if(EMSCRIPTEN)
    set( LIBKTX_FEATURE_VK_UPLOAD OFF )
endif()

if(NOT BUILD_SHARED_LIBS)
    set(LIB_TYPE STATIC)
else()
    set(LIB_TYPE SHARED)
endif()

if(MINGW)
    # Check if the Threads package is provided; if using Mingw it MIGHT be
    find_package(Threads)
elseif(LINUX)
    find_package(Threads REQUIRED)
endif()

# Source Lists

set(LIBKTX_MAIN_SRC
    include/ktx.h
    src/astc_codec.cpp
    src/bcn_common.h
    src/bcn_encoder.cpp
    src/bcn_decoder.cpp
    src/multithreading.cpp
    src/basis_sgd.h
    src/basis_transcode.cpp
    src/miniz_wrapper.cpp
    src/checkheader.c
    src/etcunpack.cxx
    src/filestream.c
    src/filestream.h
    src/formatsize.h
    src/gl_format.h
    src/glformat_str.c
    src/hashlist.c
    src/info.c
    src/ktxint.h
    src/memstream.c
    src/memstream.h
    src/strings.c
    src/swap.c
    src/texture.c
    src/texture.h
    src/texture2.c
    src/texture2.h
    src/texture_funcs.inl
    src/uthash.h
    src/vk2gl.h
    src/vk_format.h
    src/vkFormat2glFormat.inl
    src/vkFormat2glInternalFormat.inl
    src/vkFormat2glType.inl
    src/vkformat_check.c
    src/vkformat_check_variant.c
    src/vkformat_enum.h
    src/vkformat_str.c
    src/vkformat_typesize.c
    # This is included so that we can set MACOSX_PACKAGE_LOCATION to get it installed.
    ${KTX_ROOT_DIR}/external/dfdutils/KHR/khr_df.h
    ${KTX_ROOT_DIR}/utils/unused.h

)

if (LIBKTX_FEATURE_ETC_UNPACK)
    list( APPEND LIBKTX_MAIN_SRC ../external/etcdec/etcdec.cxx )
endif()

if(LIBKTX_FEATURE_GL_UPLOAD)
    list(APPEND LIBKTX_MAIN_SRC
        src/gl_funclist.inl
        src/gl_funcs.c
        src/gl_funcs.h
        src/glloader.c
    )
endif()

include(${KTX_ROOT_DIR}/cmake/fp-settings.cmake)
# To improve output determinism, enable precise floating point operations.
# Set via add_compile_options so they will be set for basisu_encoder too.
# The root KTX-Software project also sets these. Rather than figuring out
# what the parent project is, let CMake's option de-duplication do its work.
get_fp_compile_options(fp_options)
add_compile_options( ${fp_options} )

include(${KTX_ROOT_DIR}/cmake/compiler_query_genexs.cmake)

# As a reminder for future struggles to know which include file is being
# included, a very useful CLI option to know for Clang and GNUC is -H which
# makes the compiler dump the full path of each include file it has found.

# Macro for common lib settings

macro(common_libktx_settings target enable_write library_type)

    if(TARGET mkvk)
        # Creating vulkan headers only required after Vulkan Spec/SDK updates.
        add_dependencies(${target} mkvk)
    endif()

    set_target_properties(${target} PROPERTIES
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
        XCODE_ATTRIBUTE_ENABLE_HARDENED_RUNTIME "YES"
    )

    if(APPLE_LOCKED_OS)
        set_target_properties(${target} PROPERTIES
            FRAMEWORK TRUE
        )
        set_source_files_properties(
            include/ktx.h
            PROPERTIES MACOSX_PACKAGE_LOCATION Headers
        )
        set_source_files_properties(
            ${KTX_ROOT_DIR}/external/dfdutils/KHR/khr_df.h
            PROPERTIES MACOSX_PACKAGE_LOCATION Headers/KHR
        )
    else()
        # Use a FILE_SET instead of PUBLIC_HEADER because with the latter
        # the KHR subdirectory cannot be preserved.
        # Sadly FILE_SETs may not be added to FRAMEWORK targets.
        target_sources(${target}
        PUBLIC
            FILE_SET public_headers
                # FILE_SET supports having the KHR subdirectory. However a FILE SET
                # cannot be used with frameworks so keep using PUBLIC_HEADER for that
                TYPE HEADERS
                BASE_DIRS include ../external/dfdutils/
                FILES
                    include/ktx.h
                    ../external/dfdutils/KHR/khr_df.h
        )
    endif()

    if( NOT ${library_type} STREQUAL STATIC )
        # Must not call this macro for static libs on Windows. To keep
        # the if test simple, never call it for static libs. On macOS
        # and iOS Xcode knows libs aren't signed so it would ignore the
        # settings made by this macro.
        set_code_sign(${target} "NOPPS")
    endif()

    if(MSVC)
        target_compile_options( ${target} PRIVATE /W4;$<$<BOOL:${LIBKTX_WERROR}>:/WX> )
        target_compile_options( ${target} PRIVATE $<IF:$<CONFIG:Debug>,/Gz,/O2> )
        # Enable UTF-8 support
        target_compile_options( ${target} PRIVATE $<$<C_COMPILER_ID:MSVC>:/utf-8> )
        target_compile_options( ${target} PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8> )
    elseif(${CMAKE_CXX_COMPILER_ID} STREQUAL "GNU"
           OR ${CMAKE_CXX_COMPILER_ID} MATCHES "Clang")
        target_compile_options( ${target} PRIVATE -Wall -Wextra $<$<BOOL:${LIBKTX_WERROR}>:-Werror>)
        target_compile_options( ${target} PRIVATE $<IF:$<CONFIG:Debug>,-O0$<SEMICOLON>-g,-O3> )
        if(EMSCRIPTEN)
            target_link_options( ${target} PRIVATE $<IF:$<CONFIG:Debug>,-gsource-map,-O3> )
        else()
            target_link_options( ${target} PRIVATE $<IF:$<CONFIG:Debug>,-g,-O3> )
        endif()
        if(APPLE)
            target_compile_options(${target} PRIVATE $<$<BOOL:${LIBKTX_EMBED_BITCODE}>:-fembed-bitcode>)
        endif()
    else()
        message(FATAL_ERROR "${CMAKE_CXX_COMPILER_ID} not yet supported.")
    endif()

    # To influence the FP settings of apps depending on us do this. Unsure if that is
    # a wise thing hence commented.
    #target_compile_options( ${target} PUBLIC ${fp_options} )

    target_compile_definitions(
        ${target}
    PUBLIC
        "$<$<CONFIG:Debug>:_DEBUG;DEBUG>"
    PRIVATE
        LIBKTX
        SUPPORT_SOFTWARE_ETC_UNPACK=$<IF:$<BOOL:${LIBKTX_FEATURE_ETC_UNPACK}>,1,0>
    )

    # C/C++ Standard
    # Need c11 for Unicode string literals. Need c++17 because some basisu
    # include files have c++17 features.
    target_compile_features(${target} PUBLIC c_std_11 cxx_std_17)

    # Compiler Warning Flags
    if(EMSCRIPTEN)
        target_compile_options(${target} PRIVATE
            -Wno-nested-anon-types
            -Wno-gnu-anonymous-struct
        )
    else()
        target_compile_options(${target} PRIVATE
            # clang options
            $<$<CXX_COMPILER_ID:AppleClang,Clang>:
                -Wno-nested-anon-types
                -Wno-gnu-anonymous-struct
            >
            $<$<CXX_COMPILER_ID:GNU>:
                -Wno-cast-function-type
            >
            # not clang options
            $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:
                -Wno-pedantic
            >
        )
    endif()

    target_include_directories(
        ${target}
    PUBLIC
        # N.B. PUBLIC HEADER FILE_SET adds its BASE_DIRS to INTERFACE_INCLUDE_DIRECTORIES.
        # Unfortunately FILE_SET cannot be used when building a framework (iOS) so keep
        # this. It does result in `include` being in the list twice. Tolerate the duplicate
        # entry over YAI (yet another if).
        $<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        $<BUILD_INTERFACE:${KTX_ROOT_DIR}/external>
        $<BUILD_INTERFACE:${KTX_ROOT_DIR}/utils>
        ${CMAKE_SOURCE_DIR}/external/dfdutils
    )

    target_include_directories(
        ${target}
    SYSTEM PRIVATE
        ${KTX_ROOT_DIR}/other_include
    )

    if( ${library_type} STREQUAL STATIC )
        target_compile_definitions(${target} PUBLIC KHRONOS_STATIC)
    endif()

    # To reduce size, don't support transcoding to ancient formats.
    target_compile_definitions(${target} PRIVATE BASISD_SUPPORT_FXT1=0)

    if(WIN32)
        target_compile_definitions(
            ${target}
        PRIVATE
            # Only set dllexport when building a shared library.
            $<$<STREQUAL:${library_type},SHARED>:KTX_API=__declspec\(dllexport\)>
            # Code compiled with the versions shown defaults to a constexpr
            # std::mutex constructor and requires a mscvp140.dll of at least
            # version 14.40.33810.00 otherwise code creating a mutex
            # crashes mysteriously. Since many JVM installations bundle
            # their own version of the VC++ redistributables chances are
            # high they will not have a modern enough version so JNI modules
            # linked with libktx will crash when multiple threads are used,
            # as they are in the BasisU and ASTC encoders.
            #
            # To avoid this set a define to prevent the compiler using
            # constexpr mutex constructors. Remove this eventually after
            # in-use JVM installations have at least this VC runtime. Remove
            # also from ASTCENC_LIB_TARGETS settings around line 1169.
            $<$<AND:${is_msvccl},$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,19.40.33811>>:_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR>
            $<$<AND:${is_clangcl},$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,17.0.3>>:_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR>
        PUBLIC # only for basisu_c_binding.
            BASISU_NO_ITERATOR_DEBUG_LEVEL
        )
        # The generator automatically sets the needed VCLinker
        # option when a .def file is seen in sources.
        # C++ names are mangled differently according to compiler and ABI.
        # Only internalexport_write has a c++ name.
        if(MINGW)
            target_sources(
                ${target}
            PRIVATE
                def/internalexport.def
                $<${enable_write}:def/internalexport_write_mingw.def>
            )
            # Need these flags if mingw happens to target the ucrt (new) rather
            # than the legacy msvcrt. Otherwise tests will fail to run because
            # the necessary dlls will be missing. If we statically link
            # them instead it's fine. This does not cause any abberations if
            # the mingw toolchain targets msvcrt instead.
            target_link_options(${target} PUBLIC -static-libgcc -static-libstdc++)
        else()
            target_sources(
                ${target}
            PRIVATE
                def/internalexport.def
                $<${enable_write}:def/internalexport_write.def>
            )
        endif()
    elseif(EMSCRIPTEN)
        target_compile_definitions(${target} PRIVATE
            # To reduce size, don't support transcoding to formats not
            # supported # by WebGL.
            BASISD_SUPPORT_ATC=0
            BASISD_SUPPORT_PVRTC2=0
            # Don't support higher quality mode to avoid 64k table.
            BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY=0
            KTX_OMIT_VULKAN=1
        )
        target_link_options(${target} INTERFACE
#            "SHELL:-s ASSERTIONS=2"
#            "SHELL:-s SAFE_HEAP=1"
#            "SHELL:-s STACK_OVERFLOW_CHECK=2"
            "SHELL:-s ALLOW_MEMORY_GROWTH=1"
            "SHELL:-s MALLOC=emmalloc"
            "SHELL:-s FULL_ES3=1"
            "SHELL:-s GL_ENABLE_GET_PROC_ADDRESS=1" # For Emscripten 3.1.51+
        )
    endif()

    if(LIBKTX_FEATURE_KTX1)
        target_compile_definitions(${target} PUBLIC KTX_FEATURE_KTX1)
        target_sources(
            ${target}
        PRIVATE
            src/texture1.c
            src/texture1.h
        )
    endif()

    if(LIBKTX_FEATURE_KTX2)
        target_compile_definitions(${target} PUBLIC KTX_FEATURE_KTX2)
    endif()

    if(MINGW AND TARGET Threads::Threads AND CMAKE_USE_PTHREADS_INIT)
        target_compile_definitions(${target} PRIVATE WIN32_HAS_PTHREADS)
    endif()

    if(LIBKTX_FEATURE_VK_UPLOAD)
        target_sources(
            ${target}
        PRIVATE
            include/ktxvulkan.h
            src/vk_funcs.c
            src/vk_funcs.h
            src/vkloader.c
        )
        if(APPLE_LOCKED_OS)
            set_source_files_properties(
                include/ktxvulkan.h
                PROPERTIES MACOSX_PACKAGE_LOCATION Headers
            )
        else()
            target_sources(
                ${target}
            PUBLIC
                FILE_SET public_headers
                FILES
                    include/ktxvulkan.h
            )
        endif()

        target_include_directories(
            ${target}
        PRIVATE
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../external/dfdutils>
            $<INSTALL_INTERFACE:../external/dfdutils>
        )
    else()
        target_compile_definitions( ${target} PRIVATE KTX_OMIT_VULKAN=1 )
    endif()

    # Adding write capability to target ktx
    if(${enable_write})
        target_compile_definitions(
            ${target}
        PUBLIC
            KTX_FEATURE_WRITE
        PRIVATE
            BASISU_SUPPORT_OPENCL=$<IF:$<BOOL:${BASISU_OPENCL}>,1,0>
        )
        if(EMSCRIPTEN)
            target_link_options(
                ${target}
            INTERFACE
                # Default 64kb not enough for encode_uastc.
                "SHELL:-s STACK_SIZE=96kb"
            )
        endif()
        target_link_libraries(
            ${target}
        PRIVATE
            $<$<BOOL:${BASISU_OPENCL}>:${OpenCL_LIBRARY}>
        )
    endif()

    # gl_funcs.c and vk_funcs.c call dlopen and dlsym. Before glibc 2.34
    # they are in libdl.
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})

endmacro(common_libktx_settings)

macro(add_lib_dependencies target lib)
    if(NOT BUILD_SHARED_LIBS)
        # Make a single static library to simplify linking.
        target_sources(${target} PRIVATE $<TARGET_OBJECTS:${lib}>)
        target_include_directories(${target} PRIVATE $<TARGET_PROPERTY:${lib},INTERFACE_INCLUDE_DIRECTORIES>)
    else()
        target_link_libraries(${target} PRIVATE ${lib})
    endif()
endmacro(add_lib_dependencies)


macro(add_xcode_macos_archs_standard_check target)
    if(ADD_XCODE_MACOS_ARCHS_STANDARD_CHECK)
        add_custom_command(TARGET ${target} PRE_BUILD
            COMMAND /bin/sh -c [[
                expected="arm64 x86_64"
                actual="$ARCHS_STANDARD"
                if [ "$actual" != "$expected" ]; then
                    echo "ARCHS_STANDARD mismatch: got [$actual], expected [$expected]" >&2
                    echo "Please report this issue with your Xcode version and targeted macOS version." >&2
                    echo "To fix it, explicitly set CMAKE_OSX_ARCHITECTURES=\"${actual// /;}\"" >&2
                    exit 1
                else
                    echo "ARCHS_STANDARD check passed: [$actual]"
                fi
            ]]
            VERBATIM
        )
        message(STATUS "Xcode ARCHS_STANDARD check enabled on target '${target}'")
    endif()
endmacro(add_xcode_macos_archs_standard_check)

####################################################
# Basis Universal Encoder.
####################################################

set(BASISU_TOOL FALSE)
set(BASISU_EXAMPLES FALSE)
if(APPLE_MAC_OS_UNIVERSAL)
    # Force BASISU_SSE off when basisu's compile would otherwise apply -msse4.1
    # unconditionally to a slice that can't take it. That is true for
    # non-x86_64 single-arch builds (obvious) and for any multi-arch macOS
    # universal build (the arm64 slice would fail). For universal builds the
    # x86_64 slice still gets SSE re-enabled per-arch via -Xarch_x86_64 in the
    # block further down this file, so we lose no functionality here.
    # Basisu's default for BASISU_SSE is TRUE if MSVC is TRUE.
    set(BASISU_SSE FALSE)
endif()
set(BASISU_STATIC TRUE)
set(BASISU_ZSTD TRUE)
add_subdirectory(../external/basis_universal basisu-encoder)

set(DFDUTILS_DOCS OFF)
set(DFDUTILS_INSTALL OFF)
set(DFDUTILS_TESTAPPS OFF)
set(DFDUTILS_EMBED ON)
add_subdirectory(../external/dfdutils dfdutils)

###################################################
# ktx libraries
###################################################

if(LIBKTX_VERSION_FULL)
    add_library( ktx ${LIB_TYPE}
        ${LIBKTX_MAIN_SRC}
        src/basis_encode.cpp
        src/writer1.c
        src/writer2.c
    )
    common_libktx_settings(ktx 1 ${LIB_TYPE})
    add_lib_dependencies(ktx basisu_encoder)
    add_lib_dependencies(ktx dfdutils)

    add_xcode_macos_archs_standard_check(ktx)

#    get_target_property(includes ktx INTERFACE_INCLUDE_DIRECTORIES)
#    # Need this because ${INTERFACE_INCLUDE_DIRECTORIES} is a genex.
#    add_custom_target(debug_ktx_includes COMMAND ${CMAKE_COMMAND} -E echo "ktx include dirs = '${includes}'")
endif()

# Read-only library
if(LIBKTX_VERSION_READ_ONLY)
    add_library( ktx_read ${LIB_TYPE}
        ${LIBKTX_MAIN_SRC}
    )
    common_libktx_settings(ktx_read 0 ${LIB_TYPE})
    add_lib_dependencies(ktx_read basisu_encoder)
    add_lib_dependencies(ktx_read dfdutils)

    add_xcode_macos_archs_standard_check(ktx_read)

#    get_target_property(includes ktx_read INTERFACE_INCLUDE_DIRECTORIES)
#    add_custom_target(debug_ktx_read_includes COMMAND ${CMAKE_COMMAND} -E echo "ktx_read include dirs = '${includes}'")
endif()

create_version_header(src ktx)
if(PROJECT_IS_TOP_LEVEL)
    create_version_file()
endif()

# In C++ apps that use statically linked Libraries all compilatiom units must
# be compiled with matching symbol visibility settings to avoid warnings from
# clang. Many 3rd party libraries, including libassimp which is used by the
# load test apps that statically link also to several internal libraries, use
# "hidden" to avoid conflicts with other libraries.
#
# TODO: set "hidden" as a global option. I do not want to take the time right
# now to deal with the fallout from hiding globals in libktx. Apart from
# having to mark all the public symbols of libktx for clang and gcc with
# __attribute__((visibility("default"))) there will be ramifications to
# texturetests and unittests. Marking the public symbols is easy for those
# already tagged with KTX_API. But all the symbols exported via
# internalexport.def and internalexport_write.def have to be tagged with
# KTX_API which may also require additional inclusion of ktx.h to get the
# definition.
set (STATIC_APP_LIB_SYMBOL_VISIBILITY hidden)
if(NOT BUILD_SHARED_LIBS AND
   (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    set_source_files_properties(
        lib/astc_encode.cpp
        PROPERTIES COMPILE_OPTIONS "-fvisibility=hidden"
    )
endif()


####################################################
# ASTC Encoder.
####################################################

# Determine most of the ASTC-related settings automatically.

if(APPLE_MAC_OS_UNIVERSAL)
    # Set ordinary variable to override astc-encoder option's ON default
    # and hide the option.
    set(ASTCENC_UNIVERSAL_BUILD ON)
else()
    set(ASTCENC_UNIVERSAL_BUILD OFF)
endif()

# If we detect the user is doing a universal build defer to astc-encoder
# to pick the architectures. If a universal build has not been requested,
# present options to the user to turn off SIMD and, if running on x86_64
# to choose which SIMD ISA to use. On arm64 always use Neon. On unknown
# CPUs use None.
#
# On x86_64, if neither ASTCENC_ISA_SSE41 nor ASTCENC_ISA_SSE2 are defined,
# choose ASTCENC_ISA_AVX2. If ASTCENC_ISA_AVX2 fails to compile user must
# choose another x86_64 option.

if(APPLE_MAC_OS_UNIVERSAL)
    if(APPLE_MAC_OS_ARCH_x86_64h)
        list(APPEND ASTCENC_LIB_TARGETS astcenc-avx2-static)
    elseif(APPLE_MAC_OS_ARCH_x86_64)
        list(APPEND ASTCENC_LIB_TARGETS astcenc-sse4.1-static)
    endif()
    if(APPLE_MAC_OS_ARCH_arm64)
        list(APPEND ASTCENC_LIB_TARGETS astcenc-neon-static)
    endif()
else()
    set(ASTCENC_ISA_NATIVE OFF)
    set(ASTCENC_ISA_NEON OFF)
    if(NOT CPU_ARCHITECTURE STREQUAL x86_64)
        set(ASTCENC_ISA_AVX2 OFF)
        set(ASTCENC_ISA_SSE41 OFF)
        set(ASTCENC_ISA_SSE2 OFF)
    endif()

    # "" in the CACHE sets causes use of the existing documentation string.
    if(${ASTCENC_ISA_NONE})
        list(APPEND ASTCENC_LIB_TARGETS astcenc-none-static)
        set(ASTCENC_LIB_TARGET astcenc-none-static)
        if(CPU_ARCHITECTURE STREQUAL x86_64)
            set(ASTCENC_ISA_AVX2 OFF CACHE BOOL "" FORCE)
            set(ASTCENC_ISA_SSE41 OFF CACHE BOOL "" FORCE)
            set(ASTCENC_ISA_SSE2 OFF CACHE BOOL "" FORCE)
        endif()
    else()
        if(CPU_ARCHITECTURE STREQUAL x86_64 OR CPU_ARCHITECTURE STREQUAL x86_64h)
            if (${ASTCENC_ISA_SSE41})
                list(APPEND ASTCENC_LIB_TARGETS astcenc-sse4.1-static)
                set(ASTCENC_ISA_AVX2 OFF CACHE BOOL "" FORCE)
                set(ASTCENC_ISA_SSE2 OFF CACHE BOOL "" FORCE)
            elseif (${ASTCENC_ISA_SSE2})
                list(APPEND ASTCENC_LIB_TARGETS astcenc-sse2-static)
                set(ASTCENC_ISA_AVX2 OFF CACHE BOOL "" FORCE)
                set(ASTCENC_ISA_SSE41 OFF CACHE BOOL "" FORCE)
            else()
                list(APPEND ASTCENC_LIB_TARGETS astcenc-avx2-static)
                set(ASTCENC_ISA_AVX2 ON CACHE BOOL "" FORCE)
                set(ASTCENC_ISA_SSE41 OFF CACHE BOOL "" FORCE)
                set(ASTCENC_ISA_SSE2 OFF CACHE BOOL "" FORCE)
            endif()
        elseif(CPU_ARCHITECTURE STREQUAL armv8 OR CPU_ARCHITECTURE STREQUAL arm64)
            list(APPEND ASTCENC_LIB_TARGETS astcenc-neon-static)
            set(ASTCENC_ISA_NEON ON)
            set(ASTCENC_ISA_NONE OFF CACHE BOOL "" FORCE)
        else()
            message(STATUS "Unsupported ISA for ASTC on ${CPU_ARCHITECTURE} arch, using ASTCENC_ISA_NONE.")
            set(ASTCENC_ISA_NONE ON CACHE BOOL "" FORCE)
            list(APPEND ASTCENC_LIB_TARGETS astcenc-none-static)
        endif()
    endif()
endif()

# setting ASTCENC_DECOMPRESSOR to ON breaks the build, so force it to OFF
# and hide it from cmake-gui (by using type INTERNAL)
set(ASTCENC_DECOMPRESSOR OFF CACHE INTERNAL "")
set(ASTCENC_CLI OFF) # Only build as library not the CLI astcencoder
# Force static build for astc-encoder
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(../external/astc-encoder astc-encoder)
set(BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS_RESET})

foreach(ASTCENC_LIB_TARGET ${ASTCENC_LIB_TARGETS})
    set_property(TARGET ${ASTCENC_LIB_TARGET} PROPERTY POSITION_INDEPENDENT_CODE ON)
    target_compile_definitions(
        ${ASTCENC_LIB_TARGET}
    PRIVATE
        # ASTC encoder uses std::mutex. For more info. see comment about
        # same setting in libktx starting about line 618. To be eventually
        # removed as noted in that comment.
        $<$<AND:${is_msvccl},$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,19.40.33811>>:_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR>
        $<$<AND:${is_clangcl},$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,17.0.3>>:_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR>
    )
endforeach()

# On MinGW Debug builds, ASTC encoding tests "randomly" crashout at the end
# of execution if ASTC is built with SIMD enabled. To avoid these extremely
# hard-to-debug issues, just warn the user on MinGW Debug if ASTCENC SIMD is
# enabled (we use a custom target PRE_BUILD hook because on multi-generator
# builds the build type is usually known at build time).
if (MINGW AND NOT ASTCENC_ISA_NONE)
    add_custom_command(TARGET ktx PRE_BUILD
        COMMAND ${CMAKE_COMMAND} -E echo
        "$<$<CONFIG:Debug>:WARNING: MinGW Debug builds with SIMD-enabled \
ASTCENC can cause random crashes at unload time. If you face issues then \
re-build with `-DASTCENC_ISA_NONE=ON` to disable SIMD for ASTC.>"
        VERBATIM
    )
endif()

if(NOT PROJECT_IS_TOP_LEVEL AND ${CMAKE_PROJECT_NAME} STREQUAL "KTX-Software")
    # ktxdiff and the ktx CLI call astcenc_* directly. With static libs
    # the symbols ride along inside libktx, but with shared libs (Windows
    # default) they are not exported from ktx.dll and the consumers have
    # to link astcenc themselves. Propagate the full list — universal
    # builds need every per-arch variant available so the linker can
    # pick the matching slice.
    set(ASTCENC_LIB_TARGETS ${ASTCENC_LIB_TARGETS} PARENT_SCOPE)
endif()

if(LIBKTX_VERSION_FULL)
    foreach(ASTCENC_LIB_TARGET ${ASTCENC_LIB_TARGETS})
        add_lib_dependencies(ktx ${ASTCENC_LIB_TARGET})
    endforeach()
endif()
if(LIBKTX_VERSION_READ_ONLY)
    foreach(ASTCENC_LIB_TARGET ${ASTCENC_LIB_TARGETS})
        add_lib_dependencies(ktx_read ${ASTCENC_LIB_TARGET})
    endforeach()
endif()

if(APPLE_MAC_OS AND LIBKTX_FEATURE_BASISU_SSE)
    ####################################################
    # Per-architecture SSE 4.1 in universal macOS builds.
    ####################################################
    # basisu_encoder cannot enable SSE for the whole project in a universal build
    # (the -msse4.1 flag would break the arm64 slice). With BASISU_SSE OFF, basisu
    # emits BASISU_SUPPORT_SSE=0 PUBLIC and no -msse4.1; we then use clang's
    # -Xarch_<arch> driver option to inject -msse4.1 and override
    # BASISU_SUPPORT_SSE to 1 only for the x86_64 sub-invocation. -Xarch_x86_64
    # applies to the immediately-following argument only, so each flag needs its
    # own prefix. Works with any generator (Xcode, Ninja, Make) on Apple.
    if(APPLE_MAC_OS_UNIVERSAL AND (APPLE_MAC_OS_ARCH_x86_64 OR APPLE_MAC_OS_ARCH_x86_64h))
        # SHELL: prevents CMake from deduplicating the repeated -Xarch_x86_64
        # tokens, which would otherwise leave only the first flag arch-qualified.
        target_compile_options(basisu_encoder PRIVATE
            "SHELL:-Xarch_x86_64 -msse4.1"
            "SHELL:-Xarch_x86_64 -UBASISU_SUPPORT_SSE"
            "SHELL:-Xarch_x86_64 -DBASISU_SUPPORT_SSE=1"
        )
        foreach(t ktx ktx_read)
            if(TARGET ${t})
                target_compile_options(${t} PRIVATE
                    "SHELL:-Xarch_x86_64 -UBASISU_SUPPORT_SSE"
                    "SHELL:-Xarch_x86_64 -DBASISU_SUPPORT_SSE=1"
                )
            endif()
        endforeach()
    endif()
endif()


####################################################
# BCn Encoders/Decoders + RDO.
####################################################

# Force static build for bc7enc
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(${KTX_ROOT_DIR}/external/bc7enc_rdo bc7enc_rdo)
set(BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS_RESET})

if (LIBKTX_VERSION_FULL)
    add_lib_dependencies(ktx bc7enc_rdo::rgbcx)
    add_lib_dependencies(ktx bc7enc_rdo::ert)
endif()
if(LIBKTX_VERSION_READ_ONLY)
    add_lib_dependencies(ktx_read bc7enc_rdo::rgbcx)
    add_lib_dependencies(ktx_read bc7enc_rdo::ert)
endif()


# Install

if(LIBKTX_VERSION_FULL)
    list(APPEND LIBKTX_INSTALL_TARGETS ktx)
endif()
# ktx_read has never been included in the install packages and no
# issues have been filed. Only install it if building static libs
# or full version is not being built.
if(LIBKTX_VERSION_READ_ONLY AND NOT (BUILD_SHARED_LIBRARIES OR LIBKTX_VERSION_FULL))
    list(APPEND LIBKTX_INSTALL_TARGETS ktx_read)
endif()

get_target_property(targetIsFw ktx FRAMEWORK)
# Have library's name links as separate component
install(TARGETS ${LIBKTX_INSTALL_TARGETS}
    EXPORT KTXTargets
    ARCHIVE
        DESTINATION ${CMAKE_INSTALL_LIBDIR}
        COMPONENT library
    FRAMEWORK
        DESTINATION ${CMAKE_INSTALL_LIBDIR}
        COMPONENT library
    LIBRARY
        DESTINATION ${CMAKE_INSTALL_LIBDIR}
        COMPONENT library
        NAMELINK_SKIP
    RUNTIME
        DESTINATION ${CMAKE_INSTALL_BINDIR}
        COMPONENT library
    FILE_SET public_headers
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        COMPONENT dev
)
if(APPLE OR LINUX)
    install(TARGETS ${LIBKTX_INSTALL_TARGETS}
        LIBRARY
            DESTINATION ${CMAKE_INSTALL_LIBDIR}
            COMPONENT library
            NAMELINK_ONLY
    )
endif()

install(EXPORT KTXTargets
    FILE KtxTargets.cmake
    NAMESPACE KTX::
    DESTINATION lib/cmake/ktx
    COMPONENT dev
)

include(CMakePackageConfigHelpers)
write_basic_package_version_file(
    "KtxConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion
)

install( FILES
    "cmake/KtxConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/KtxConfigVersion.cmake"
    DESTINATION lib/cmake/ktx
    COMPONENT dev
)

# vim:ai:ts=4:sts=2:sw=2:expandtab
