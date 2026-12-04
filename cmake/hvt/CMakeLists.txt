# Autodesk's Hydra Viewport Toolbox (HVT), from the external/hydra-viewport-toolbox submodule
# (docs/HYDRA_VIEWPORT_TOOLBOX.md §6 "How it is built"): the `hvt` target, a static library that
# usdcc_usd_ui links privately.
#
# In a directory of its own because HVT's CMakeLists.txt is written to be the top-level
# project. Whatever it finds undefined it defines as a cache variable, and a cache variable
# applies to all of usdcc: the output folders (every program and library of ours would land in
# HVT's bin/), BUILD_SHARED_LIBS, the build type, the install prefix, and its options with
# generic names (ENABLE_TESTS, ENABLE_PRECOMPILED_HEADERS, ...). Set here first, as normal
# variables of this directory, they stay in it: HVT's set_if_not_defined() leaves a defined
# variable alone, and its option() calls do the same (policy CMP0077, NEW from its
# cmake_minimum_required).

# Its library, static: no DLL of its own to deploy and sign. Inside a shared library
# (usdcc_usd_ui), so position-independent; HVT sets that itself.
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")
# It would set the install prefix, forced, to its own folder when it is still the default.
set(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT OFF)
# A multi-config generator has no build type; HVT would cache "Release" for all of usdcc.
if(NOT DEFINED CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
endif()

# The library alone: no tests or their framework, no Vulkan, no benchmarks, no compiler cache
# of its own, and its warnings not errors (a newer compiler than Autodesk's mustn't fail our
# build). Stock OpenUSD: ENABLE_ADSK_OPENUSD_PENDING stays off.
set(ENABLE_TESTS OFF)
set(HVT_BUILD_TEST_FRAMEWORK OFF)
set(ENABLE_BENCHMARKS OFF)
set(HVT_ENABLE_VULKAN OFF)
set(ENABLE_COMPILER_CACHE OFF)
set(ENABLE_WARNINGS_AS_ERRORS OFF)
set(ENABLE_ADSK_OPENUSD_PENDING OFF)
set(HVT_CODESIGN OFF)
set(HVT_RELEASE_ONLY_VCPKG_DEPS OFF)
# No precompiled headers with MSVC. On Windows every usdcc library exports all its symbols
# (WINDOWS_EXPORT_ALL_SYMBOLS, usdcc_export_library()), and CMake's generated list has an entry
# "__", its reading of the precompiled header's marker symbol (__@@_PchSym_@00@...). The linker
# resolves it to the one marker in the library; a static HVT built with its own precompiled
# header brings a second, and usdcc_usd_ui's link fails (LNK2001: unresolved external symbol __).
if(MSVC)
    set(ENABLE_PRECOMPILED_HEADERS OFF)
else()
    set(ENABLE_PRECOMPILED_HEADERS ON)
endif()
# OpenUSD's pxr/base/tf/hashset.h includes libstdc++'s deprecated <ext/hash_set>, and GCC warns in
# every file of HVT's that reaches it (HVT turns the same warning off when its warnings are
# errors). Ours, through the same header, don't warn: OpenUSD's headers are system headers there.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-Wno-deprecated)
endif()
# As HVT's default, set here only so it stays out of usdcc's cache.
set(ENABLE_LIMITED_DEBUG_INFO ON)

# Our OpenUSD, the one FindUSD found (pxr_FOUND is set, so HVT doesn't look again). Without it
# HVT would take OpenUSD from vcpkg's folder, as our build uses vcpkg's toolchain. The release
# install serves every configuration, as for usdcc (the top-level CMakeLists.txt, MSVC).
set(OPENUSD_INSTALL_PATH "${pxr_DIR}")
set(OPENUSD_INSTALL_PATH_DEBUG "${pxr_DIR}")

add_subdirectory("${PROJECT_SOURCE_DIR}/external/hydra-viewport-toolbox" hydra-viewport-toolbox EXCLUDE_FROM_ALL)

# HVT's headers are system headers where we include them, as OpenUSD's are: our warnings
# (UsdccWarnings.cmake, errors on CI) are for our code. Clang's -Wshadow, for one, stops at a
# local of outlineMaskTask.h's operator<< that shadows a field. HVT's own files keep its flags.
get_target_property(_hvt_includes hvt INTERFACE_INCLUDE_DIRECTORIES)
if(_hvt_includes)
    set_property(TARGET hvt APPEND PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${_hvt_includes})
endif()

# What usdcc ships of it: the shaders and gizmo files HVT reads at run time (hvtResourceFolder()
# in hvt_resources.h), and its licence (tools/deploy.py).
set(USDCC_HVT_RESOURCES_DIR "${PROJECT_SOURCE_DIR}/external/hydra-viewport-toolbox/include/hvt/resources"
    CACHE INTERNAL "HVT's resource folder in the source tree")
