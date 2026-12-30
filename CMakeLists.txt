#================================
# SDHLT
#================================

cmake_minimum_required(VERSION 3.20)

project(sdhlt
    DESCRIPTION "seedee's Half-Life Compilation Tools"
    LANGUAGES CXX
)

message("${CMAKE_PROJECT_NAME} > Starting configuration for ${CMAKE_PROJECT_DESCRIPTION}")

#================
# Build type
#================

# With single-config generators (Makefiles, Ninja) an unset CMAKE_BUILD_TYPE
# means no optimisation flags at all, which silently produces compile tools
# several times slower than intended. Default to Release.
get_property(SDHLT_IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if (NOT SDHLT_IS_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type." FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        Debug Release RelWithDebInfo MinSizeRel)
    message("${CMAKE_PROJECT_NAME} > CMAKE_BUILD_TYPE was not set, defaulting to Release")
endif()

option(SDHLT_LTO "Enable link time optimisation for Release builds." OFF)
option(SDHLT_STRONG_WARNINGS "Enable strong compiler warnings." ON)
option(SDHLT_WARNINGS_AS_ERRORS
    "Treat compiler warnings as errors (legacy warning debt may require a staged cleanup)." OFF)
option(SDHLT_COMPILER_CACHE "Use sccache or ccache when one is available." ON)

if (SDHLT_COMPILER_CACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(SDHLT_COMPILER_CACHE_PROGRAM NAMES sccache ccache)
    if (SDHLT_COMPILER_CACHE_PROGRAM)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${SDHLT_COMPILER_CACHE_PROGRAM}"
            CACHE FILEPATH "Compiler cache launcher." FORCE)
        message("${CMAKE_PROJECT_NAME} > Compiler cache: ${SDHLT_COMPILER_CACHE_PROGRAM}")
    else()
        message("${CMAKE_PROJECT_NAME} > Compiler cache requested but sccache/ccache was not found; continuing without it")
    endif()
endif()

# Instruction set, applied to RAD only. Measured on ba_dust_island with MSVC
# 19.44, RAD single-threaded, CPU time, interleaved pairs: 4-5% faster, .bsp
# byte-identical. RAD is ~98% of a compile, so that is where the whole benefit
# is.
#
# It is RAD only on purpose. Building CSG/BSP/VIS with /arch:AVX2 changes their
# floating-point results, and on koth_sandy that produced a .bsp whose vis data
# made RAD abort with "DecompressVis Overflow". Those three decide the map's
# geometry and PVS; a few percent is not worth risking what they emit. RAD only
# writes light data, and that came out identical on every map tested.
#
# WARNING: an AVX2 build does not start at all on a CPU without AVX2 - anything
# before Intel Haswell (2013) or AMD Excavator (2015) - and the failure is a
# silent illegal-instruction crash, not a message. New build trees therefore
# default to portable; existing configured build trees keep their cached value.
set(SDHLT_ARCH "" CACHE STRING "Instruction set for RAD: empty (portable), avx2, or native.")
set_property(CACHE SDHLT_ARCH PROPERTY STRINGS "" avx2 native)

option(SDHLT_ARCH_ALL "Apply SDHLT_ARCH to CSG/BSP/VIS as well. See the warning above." OFF)

if (SDHLT_ARCH)
    if (MSVC)
        if (SDHLT_ARCH STREQUAL "native")
            # MSVC has no -march=native equivalent; AVX2 is the sensible ceiling.
            set(SDHLT_ARCH_FLAGS /arch:AVX2)
        else()
            # /arch: is case sensitive: "/arch:avx2" is silently ignored with
            # "cl : Command line warning D9002", so the build looks fine and is
            # not actually vectorised.
            string(TOUPPER "${SDHLT_ARCH}" SDHLT_ARCH_UPPER)
            set(SDHLT_ARCH_FLAGS /arch:${SDHLT_ARCH_UPPER})
        endif()
    else()
        if (SDHLT_ARCH STREQUAL "native")
            set(SDHLT_ARCH_FLAGS -march=native)
        else()
            set(SDHLT_ARCH_FLAGS -m${SDHLT_ARCH})
        endif()
    endif()
    message("${CMAKE_PROJECT_NAME} > RAD will be built for ${SDHLT_ARCH}: it will not run on CPUs without it")
endif()

# Counters in the innermost ray-casting functions. Off by default: TestLine_r is
# entered ~1.8 billion times per map, so even a disabled check is not free.
# Phase-level timing via RAD's -profile works without this.
option(SDHLT_PROFILE "Instrument the inner ray-casting functions." OFF)
if (SDHLT_PROFILE)
    add_compile_definitions(SDHLT_PROFILE)
    message("${CMAKE_PROJECT_NAME} > Inner-loop profiling counters enabled")
endif()

option(SDHLT_OUTPUT_IN_BUILD_TREE
    "Keep executables inside this build tree (required for side-by-side variants)." OFF)
if (SDHLT_OUTPUT_IN_BUILD_TREE)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
else()
    # Preserve the historical one-build workflow used by map editors and local
    # development. Presets opt into isolated output so portable and AVX2 can
    # never satisfy each other's Ninja timestamps.
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tools")
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tools")
endif()

#================
# Configuration
#================

set(SDHLT_PREFIX "sd" CACHE STRING "Executable prefix.")
set(SDHLT_GAME_PREFIX "HL" CACHE STRING "Executable game prefix.")

message("${CMAKE_PROJECT_NAME} > Tools will use prefix \"${SDHLT_PREFIX}${SDHLT_GAME_PREFIX}\"")

set(SDHLT_DIR ${CMAKE_SOURCE_DIR}/src/sdhlt)

#================
# Common
#================

set(COMMON_DIR ${SDHLT_DIR}/common)
set(TEMPLATE_DIR ${SDHLT_DIR}/template)

set(COMMON_SOURCES
    ${COMMON_DIR}/blockmem.cpp
    ${COMMON_DIR}/bspfile.cpp
    ${COMMON_DIR}/cmdlib.cpp
    ${COMMON_DIR}/cmdlinecfg.cpp
    ${COMMON_DIR}/filelib.cpp
    ${COMMON_DIR}/log.cpp
    ${COMMON_DIR}/mathlib.cpp
    ${COMMON_DIR}/profiling.cpp
    ${COMMON_DIR}/messages.cpp
    ${COMMON_DIR}/scriplib.cpp
    ${COMMON_DIR}/threads.cpp
    ${COMMON_DIR}/winding.cpp
)

set(COMMON_HEADERS
    ${TEMPLATE_DIR}/basictypes.h
    ${COMMON_DIR}/blockmem.h
    ${COMMON_DIR}/boundingbox.h
    ${COMMON_DIR}/bspfile.h
    ${COMMON_DIR}/cmdlib.h
    ${COMMON_DIR}/cmdlinecfg.h
    ${COMMON_DIR}/filelib.h
    ${COMMON_DIR}/hlassert.h
    ${COMMON_DIR}/log.h
    ${COMMON_DIR}/mathlib.h
    ${COMMON_DIR}/profiling.h
    ${COMMON_DIR}/mathtypes.h
    ${COMMON_DIR}/messages.h
    ${COMMON_DIR}/scriplib.h
    ${COMMON_DIR}/threads.h
    ${COMMON_DIR}/win32fix.h
    ${COMMON_DIR}/winding.h
)

#================
# BSP
#================

set(BSP_DIR ${SDHLT_DIR}/sdHLBSP)

set(BSP_SOURCES
    ${COMMON_SOURCES}
    ${BSP_DIR}/brink.cpp
    ${BSP_DIR}/merge.cpp
    ${BSP_DIR}/outside.cpp
    ${BSP_DIR}/portals.cpp
    ${BSP_DIR}/qbsp.cpp
    ${BSP_DIR}/solidbsp.cpp
    ${BSP_DIR}/surfaces.cpp
    ${BSP_DIR}/tjunc.cpp
    ${BSP_DIR}/writebsp.cpp
)

set(BSP_HEADERS
    ${COMMON_HEADERS}
    ${BSP_DIR}/bsp5.h
)

#================
# CSG
#================

set(CSG_DIR ${SDHLT_DIR}/sdHLCSG)

set(CSG_SOURCES
    ${COMMON_SOURCES}
    ${CSG_DIR}/ansitoutf8.cpp
    ${CSG_DIR}/brush.cpp
    ${CSG_DIR}/brushunion.cpp
    ${CSG_DIR}/hullfile.cpp
    ${CSG_DIR}/map.cpp
    ${CSG_DIR}/mergeents.cpp
    ${CSG_DIR}/properties.cpp
    ${CSG_DIR}/qcsg.cpp
    ${CSG_DIR}/texreport.cpp
    ${CSG_DIR}/textures.cpp
    ${CSG_DIR}/wadcfg.cpp
    ${CSG_DIR}/wadpath.cpp
)

set(CSG_HEADERS
    ${COMMON_HEADERS}
    ${CSG_DIR}/csg.h
    ${CSG_DIR}/wadpath.h
)

#================
# RAD
#================

set(RAD_DIR ${SDHLT_DIR}/sdHLRAD)

set(RAD_SOURCES
    ${COMMON_SOURCES}
    ${RAD_DIR}/colorgrade.cpp
    ${RAD_DIR}/compress.cpp
    ${RAD_DIR}/lerp.cpp
    ${RAD_DIR}/lightmap.cpp
    ${RAD_DIR}/loadtextures.cpp
    ${RAD_DIR}/mathutil.cpp
	${RAD_DIR}/meshdesc.cpp
	${RAD_DIR}/meshtrace.cpp
    ${RAD_DIR}/nomatrix.cpp
    ${RAD_DIR}/progmesh.cpp
    ${RAD_DIR}/gpu_gather.cpp
    ${RAD_DIR}/qrad.cpp
    ${RAD_DIR}/qradutil.cpp
    ${RAD_DIR}/raybench.cpp
    ${RAD_DIR}/sparse.cpp
	${RAD_DIR}/stringlib.cpp
	${RAD_DIR}/studio.cpp
    ${RAD_DIR}/trace.cpp
    ${RAD_DIR}/transfers.cpp
    ${RAD_DIR}/transparency.cpp
    ${RAD_DIR}/vismatrix.cpp
    ${RAD_DIR}/vismatrixutil.cpp
)

set(RAD_HEADERS
    ${COMMON_HEADERS}
    ${COMMON_DIR}/anorms.h
    ${RAD_DIR}/colorgrade.h
    ${RAD_DIR}/compress.h
	${RAD_DIR}/list.h
	${RAD_DIR}/meshdesc.h
	${RAD_DIR}/meshtrace.h
    ${RAD_DIR}/gpu_gather.h
    ${RAD_DIR}/gpu/gpu.h
    ${RAD_DIR}/gpu/shaders/bounce.comp
    ${RAD_DIR}/gpu/spirv/bounce_spirv.h
    ${RAD_DIR}/qrad.h
    ${RAD_DIR}/raybench.h
)

#================
# VIS
#================

set(VIS_DIR ${SDHLT_DIR}/sdHLVIS)

set(VIS_SOURCES
    ${COMMON_SOURCES}
    ${VIS_DIR}/flow.cpp
    ${VIS_DIR}/vis.cpp
    ${VIS_DIR}/zones.cpp
)

set(VIS_HEADERS
    ${COMMON_HEADERS}
    ${VIS_DIR}/vis.h
    ${VIS_DIR}/zones.h
)

#================
# RIPENT
#================

set(RIPENT_DIR ${SDHLT_DIR}/sdRIPENT)

set(RIPENT_SOURCES
    ${COMMON_SOURCES}
    ${RIPENT_DIR}/ripent.cpp
)

set(RIPENT_HEADERS
    ${COMMON_HEADERS}
    ${RIPENT_DIR}/ripent.h
)

#================
# Include
#================

include_directories(
    ${SDHLT_DIR}/common
    ${SDHLT_DIR}/template
)

#================
# System config
#================

if (${CMAKE_SYSTEM_NAME} MATCHES "Linux")
    # No -O flag here on purpose: CMAKE_BUILD_TYPE supplies one (-O3 for
    # Release) and GCC honours the last -O on the command line, so a hardcoded
    # -O2 listed after it would silently downgrade every Release build.
    add_compile_options(
        -fno-strict-aliasing
        -pthread
        -pipe
    )
    add_compile_definitions(
        VERSION_LINUX
        SYSTEM_POSIX
        STDC_HEADERS
        HAVE_FCNTL_H
        HAVE_PTHREAD_H
        HAVE_STDDEF_H
        HAVE_SYS_RESOURCE_H
        HAVE_SYS_STAT_H
        HAVE_SYS_TIME_H
        HAVE_UNISTD_H
    )
    message("${CMAKE_PROJECT_NAME} > Configuring for ${CMAKE_SYSTEM_NAME}")
elseif (${CMAKE_SYSTEM_NAME} MATCHES "Windows")
    option(SDHLT_64BIT "Flag targets as 64-bit." ON)
    if (SDHLT_64BIT)
        add_compile_definitions(VERSION_64BIT)
    else()
        add_compile_definitions(VERSION_32BIT)
    endif()
    add_compile_definitions(
        SYSTEM_WIN32
        STDC_HEADERS
        _CRT_SECURE_NO_WARNINGS
    )
    message("${CMAKE_PROJECT_NAME} > Configuring for ${CMAKE_SYSTEM_NAME}")
else()
    add_compile_definitions(VERSION_OTHER)
    message("${CMAKE_PROJECT_NAME} > WARNING: Unknown system \"${CMAKE_SYSTEM_NAME}\"")
endif()

# Keep the legacy codebase observable without turning its existing warning
# debt into an overnight build break.  CI compiles with these warnings on, but
# deliberately does not use /WX or -Werror yet.
if (SDHLT_STRONG_WARNINGS)
    if (MSVC)
        add_compile_options(/W4)
        if (SDHLT_WARNINGS_AS_ERRORS)
            add_compile_options(/WX)
        endif()
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        add_compile_options(-Wall -Wextra -Wshadow)
        if (SDHLT_WARNINGS_AS_ERRORS)
            add_compile_options(-Werror)
        endif()
    endif()
endif()

#================
# Targets
#================

add_executable(BSP ${BSP_SOURCES} ${BSP_HEADERS})
add_executable(CSG ${CSG_SOURCES} ${CSG_HEADERS})
add_executable(RAD ${RAD_SOURCES} ${RAD_HEADERS})
add_executable(VIS ${VIS_SOURCES} ${VIS_HEADERS})
add_executable(RIPENT ${RIPENT_SOURCES} ${RIPENT_HEADERS})

# The original RAD/VIS/RIPENT sources still carry a known warning backlog.
# Keep /W4 visible in ordinary builds, but make the opt-in /WX build useful:
# these are the only legacy diagnostic classes currently allowlisted for those
# three targets. Warnings in BSP/CSG/common, and warning IDs outside this list,
# still fail the strict build. Remove entries as each source file is cleaned.
if (SDHLT_WARNINGS_AS_ERRORS)
    if (MSVC)
        set(SDHLT_LEGACY_MSVC_WARNING_ALLOWLIST
            /wd4018 /wd4100 /wd4101 /wd4189 /wd4267 /wd4302 /wd4311
            /wd4389 /wd4456 /wd4457 /wd4505 /wd4701 /wd4703 /wd4706)
        foreach(_target RAD VIS RIPENT)
            target_compile_options(${_target} PRIVATE
                ${SDHLT_LEGACY_MSVC_WARNING_ALLOWLIST})
        endforeach()
    elseif (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        set(SDHLT_LEGACY_GNU_WARNING_ALLOWLIST
            -Wno-sign-compare -Wno-unused-parameter -Wno-unused-variable
            -Wno-shadow -Wno-conversion -Wno-pointer-to-int-cast
            -Wno-parentheses)
        foreach(_target RAD VIS RIPENT)
            target_compile_options(${_target} PRIVATE
                ${SDHLT_LEGACY_GNU_WARNING_ALLOWLIST})
        endforeach()
    endif()
endif()

set_target_properties(BSP CSG RAD VIS
    PROPERTIES
        PREFIX ${SDHLT_PREFIX}${SDHLT_GAME_PREFIX}
)
set_target_properties(RIPENT
    PROPERTIES
        PREFIX ${SDHLT_PREFIX}
)

# RelWithDebInfo releases publish linker PDBs separately from the runtime ZIP.
# Keep them inside the build tree so portable and AVX2 builds cannot overwrite
# one another.
if (MSVC)
    set_target_properties(BSP PROPERTIES
        PDB_NAME "BSP"
        PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols")
    set_target_properties(CSG PROPERTIES
        PDB_NAME "CSG"
        PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols")
    set_target_properties(RAD PROPERTIES
        PDB_NAME "RAD"
        PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols")
    set_target_properties(VIS PROPERTIES
        PDB_NAME "VIS"
        PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols")
    set_target_properties(RIPENT PROPERTIES
        PDB_NAME "RIPENT"
        PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols")
endif()

if (MSVC)
    # VIS recurses one ~5 KB frame per leaf of a portal flow, and a flow thread
    # that waits runs other flows on top of its own stack. Reserve the 8 MB a
    # Linux thread gets by default instead of the 1 MB Windows default.
    target_link_options(VIS PRIVATE /STACK:8388608)
endif()

if (SDHLT_ARCH_FLAGS)
    target_compile_options(RAD PRIVATE ${SDHLT_ARCH_FLAGS})
    if (SDHLT_ARCH_ALL)
        target_compile_options(BSP PRIVATE ${SDHLT_ARCH_FLAGS})
        target_compile_options(CSG PRIVATE ${SDHLT_ARCH_FLAGS})
        target_compile_options(VIS PRIVATE ${SDHLT_ARCH_FLAGS})
        target_compile_options(RIPENT PRIVATE ${SDHLT_ARCH_FLAGS})
        message(WARNING "${CMAKE_PROJECT_NAME} > SDHLT_ARCH_ALL is on: CSG/BSP/VIS change their floating-point results, which has produced unusable .bsp files")
    endif()
endif()

# Optional second tracer for -raybench, so the ray casting rate of the BSP walk
# can be compared against a production BVH on the same rays and the same map.
# Investigation only: nothing in a normal build links against it.
#
#   cmake -B build -S . -DSDHLT_EMBREE=ON -DEMBREE_ROOT=<embree sdk dir>
option(SDHLT_EMBREE "Build -raybench with an Embree comparison tracer." OFF)

if (SDHLT_EMBREE)
    if (NOT EMBREE_ROOT)
        message(FATAL_ERROR "${CMAKE_PROJECT_NAME} > SDHLT_EMBREE needs -DEMBREE_ROOT=<dir with include/ and lib/>")
    endif()
    target_compile_definitions(RAD PRIVATE SDHLT_EMBREE)
    target_include_directories(RAD PRIVATE ${EMBREE_ROOT}/include)
    target_link_libraries(RAD PRIVATE ${EMBREE_ROOT}/lib/embree4.lib)
    message("${CMAKE_PROJECT_NAME} > -raybench will include the Embree tracer (${EMBREE_ROOT})")
endif()

# RAD's -gpu: Vulkan compute for direct-light gathering and Sparse transfers.
#
# It costs nothing to build in and nothing to ship: the Vulkan loader is opened
# by name at runtime, so a machine with no Vulkan driver simply gets the CPU
# path and a warning. The Khronos headers and the compiled SPIR-V kernels are
# both in the tree, so no Vulkan SDK is needed to build - only to regenerate a
# kernel after editing its .comp (scripts/gen_spirv.py).
option(SDHLT_GPU "Build the Vulkan compute backend for RAD's -gpu." ON)

if (SDHLT_GPU)
    target_sources(RAD PRIVATE ${RAD_DIR}/gpu/gpu.cpp)
    target_compile_definitions(RAD PRIVATE SDHLT_GPU)
    target_include_directories(RAD PRIVATE ${RAD_DIR}/gpu)
    if (UNIX)
        target_link_libraries(RAD PRIVATE ${CMAKE_DL_LIBS})
    endif()
endif()

target_compile_definitions(BSP PRIVATE SDHLBSP DOUBLEVEC_T)
target_compile_definitions(CSG PRIVATE SDHLCSG DOUBLEVEC_T)
target_compile_definitions(RAD PRIVATE SDHLRAD)
target_compile_definitions(VIS PRIVATE SDHLVIS)
target_compile_definitions(RIPENT PRIVATE SDRIPENT)

#================
# Install
#================

# "cmake --install build --prefix <dir>" produces a directory that can be
# pointed at directly from a map editor's build configuration: the five tools
# plus the support files a compile needs (sdhlt.wad is required by every map,
# sdhlt.fgd by the editor, lights.rad by RAD).

install(TARGETS BSP CSG RAD VIS RIPENT
    RUNTIME DESTINATION .
)

install(FILES
        ${CMAKE_SOURCE_DIR}/tools/sdhlt.wad
        ${CMAKE_SOURCE_DIR}/tools/sdhlt.fgd
        ${CMAKE_SOURCE_DIR}/tools/lights.rad
        ${CMAKE_SOURCE_DIR}/tools/settings.txt
        ${CMAKE_SOURCE_DIR}/tools/wad.cfg
    DESTINATION .
)

install(FILES
        ${CMAKE_SOURCE_DIR}/README.md
        ${CMAKE_SOURCE_DIR}/CHANGELOG.md
        ${CMAKE_SOURCE_DIR}/LICENSE.md
    DESTINATION .
)

# Exercise the same install tree users receive, including settings.txt beside
# all five executables. This catches packaging-only regressions that running a
# binary directly from its build directory cannot see.
include(CTest)
if (BUILD_TESTING)
    add_executable(gather_schedule_test tests/gather_schedule.cpp)
    target_compile_features(gather_schedule_test PRIVATE cxx_std_17)
    add_test(NAME rad-gather-schedule COMMAND gather_schedule_test)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if (Python3_Interpreter_FOUND)
        add_test(NAME package-layout-smoke
            COMMAND "${CMAKE_COMMAND}"
                "-DSDHLT_BUILD_DIR=${CMAKE_BINARY_DIR}"
                "-DSDHLT_INSTALL_DIR=${CMAKE_BINARY_DIR}/package-smoke"
                "-DSDHLT_CONFIG=$<CONFIG>"
                "-DSDHLT_PYTHON=${Python3_EXECUTABLE}"
                "-DSDHLT_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                -P "${CMAKE_SOURCE_DIR}/tests/package_smoke.cmake")
        set_tests_properties(package-layout-smoke PROPERTIES TIMEOUT 120)
        add_test(NAME large-faces
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/large_faces.py"
                --tools-dir "$<TARGET_FILE_DIR:CSG>")
        set_tests_properties(large-faces PROPERTIES TIMEOUT 120)
        add_test(NAME nulldetail-texture
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tests/nulldetail_texture.py"
                --tools-dir "$<TARGET_FILE_DIR:CSG>"
                --sdhlt-wad "${CMAKE_SOURCE_DIR}/tools/sdhlt.wad")
        set_tests_properties(nulldetail-texture PROPERTIES TIMEOUT 120)
    else()
        message(WARNING "${CMAKE_PROJECT_NAME} > Python was not found; package-layout-smoke is disabled")
    endif()
endif()

#================
# Package
#================

set(CPACK_PACKAGE_NAME "ReSDHLT")
set(CPACK_PACKAGE_VENDOR "ReSDHLT")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${CMAKE_PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "ReSDHLT")
set(CPACK_PACKAGE_FILE_NAME "ReSDHLT-${CMAKE_SYSTEM_NAME}")
set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_SOURCE_DIR}/LICENSE.md)
set(CPACK_VERBATIM_VARIABLES ON)

if (${CMAKE_SYSTEM_NAME} MATCHES "Windows")
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()

include(CPack)

#================
# Optimisation
#================

if (SDHLT_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT SDHLT_LTO_OK OUTPUT SDHLT_LTO_MSG)

    if (SDHLT_LTO_OK)
        set_property(TARGET BSP CSG RAD VIS RIPENT
            PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        message("${CMAKE_PROJECT_NAME} > Link time optimisation enabled for Release")
    else()
        message(WARNING "${CMAKE_PROJECT_NAME} > Link time optimisation unavailable: ${SDHLT_LTO_MSG}")
    endif()
endif()
