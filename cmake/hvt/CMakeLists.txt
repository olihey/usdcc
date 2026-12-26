# Autodesk's Hydra Viewport Toolbox (HVT), from the external/hydra-viewport-toolbox submodule
# (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6 "How it is built"): the `hvt` target, a static
# library that usdcc_usd_ui links privately.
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

# Our fixes to HVT, until Autodesk's own code has them: each one a source file of HVT's that a
# target compiles from a copy in our build folder, with pieces of text replaced. The
# submodule stays as Autodesk has it. A replacement that no longer finds its text stops the
# configure: HVT changed there, so look whether the fix is in it now (then drop it here) or
# where it moved to.
#   target  - HVT's target that compiles the file
#   file    - the file, from HVT's source/ folder
#   find    - the text to replace, found exactly once
#   replace - what it becomes
#   ...     - more find and replace pairs, in the same file
function(usdcc_patch_hvt_source target file find replace)
    set(_original "${PROJECT_SOURCE_DIR}/external/hydra-viewport-toolbox/source/${file}")
    file(READ "${_original}" _text)
    # The pairs by ARGV index, not as a list: their C++ has semicolons in it.
    math(EXPR _last_find "${ARGC} - 2")
    foreach(_i RANGE 2 ${_last_find} 2)
        math(EXPR _j "${_i} + 1")
        set(_find "${ARGV${_i}}")
        set(_replace "${ARGV${_j}}")
        string(FIND "${_text}" "${_find}" _first)
        string(FIND "${_text}" "${_find}" _last REVERSE)
        if(_first EQUAL -1 OR NOT _first EQUAL _last)
            message(FATAL_ERROR "HVT patch: the text to replace in source/${file} is no longer there "
                                "exactly once (cmake/hvt/CMakeLists.txt). Is the fix in HVT now?")
        endif()
        string(REPLACE "${_find}" "${_replace}" _text "${_text}")
    endforeach()
    set(_patched "${CMAKE_CURRENT_BINARY_DIR}/patched/${file}")
    # Written only when it changes, or every configure would rebuild it.
    set(_previous "")
    if(EXISTS "${_patched}")
        file(READ "${_patched}" _previous)
    endif()
    if(NOT _previous STREQUAL _text)
        file(WRITE "${_patched}" "${_text}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_original}")

    get_target_property(_dir ${target} SOURCE_DIR)
    get_target_property(_sources ${target} SOURCES)
    set(_found OFF)
    set(_kept)
    foreach(_source IN LISTS _sources)
        get_filename_component(_absolute "${_source}" ABSOLUTE BASE_DIR "${_dir}")
        if(_absolute STREQUAL _original)
            set(_found ON)
        else()
            list(APPEND _kept "${_source}")
        endif()
    endforeach()
    if(NOT _found)
        message(FATAL_ERROR "HVT patch: ${target} no longer compiles source/${file}.")
    endif()
    set_property(TARGET ${target} PROPERTY SOURCES ${_kept} "${_patched}")
    # Its "..." includes, from the folder of the original.
    get_filename_component(_original_dir "${_original}" DIRECTORY)
    set_property(SOURCE "${_patched}" TARGET_DIRECTORY ${target} APPEND PROPERTY INCLUDE_DIRECTORIES "${_original_dir}")
endfunction()

# The selection outline a frame late on macOS (#187, phase 3). OutlineMaskTask's compute shader
# writes the mask texture, but binds it without `writable`. HgiMetal then declares the texture
# read-only to Metal (useResource:usage: without MTLResourceUsageWrite), so Metal doesn't order
# the overlay task's read after the write: the overlay draws the mask of the frame before, the
# previous selection's outline. GL ignores the flag. Reported upstream as
# https://github.com/Autodesk/hydra-viewport-toolbox/issues/251: remove once HVT has the fix.
usdcc_patch_hvt_source(hvt_tasks "tasks/outline/outlineMaskTask.cpp"
    "        outputTextureDesc.resourceType = HgiBindResourceTypeStorageImage;\n"
    "        outputTextureDesc.resourceType = HgiBindResourceTypeStorageImage;\n        outputTextureDesc.writable     = true;\n")

# A crash when a render index of Cycles is freed: a viewport on Cycles switched to another
# renderer, or deleted (its panel or stage closed, the app quit). RenderIndexProxy's destructor
# calls GarbageCollect() on the delegate's resource registry without looking whether there is
# one, and Cycles' delegate returns an empty pointer (HdCyclesDelegate::GetResourceRegistry()):
# a read of address 0 in HdResourceRegistry::GarbageCollect(). The text to replace has no line
# end in it, so it is found whatever line endings the checkout has. Not reported upstream yet:
# remove once HVT has the fix.
usdcc_patch_hvt_source(hvt_engine "engine/renderIndexProxy.cpp"
    "_renderDelegate->GetResourceRegistry()->GarbageCollect();"
    "if (const auto registry = _renderDelegate->GetResourceRegistry()) { registry->GarbageCollect(); }")

# RenderMan's viewport without its camera light (#264). For a renderer other than Storm, HVT
# gives its built-in lights a light shader network (a PxrDistantLight for the camera light, as
# UsdImagingGL's task controller does), which hdPrman needs to make a light at all: without it
# hdPrman warns "Could not populate shading nodes for light" and leaves the light out. HVT's
# scene index backend keeps that network under a key of its own, materialNetworkMap, which
# only its scene delegate backend reads; through a scene index, a delegate's
# GetMaterialResource() reads the material schema. So the light also has its network there,
# as OpenUSD's HdxTaskControllerSceneIndex gives it, and it is dirtied with the light. Its
# diffuse and specular are pi, also as OpenUSD has them, so that a white surface facing the
# camera light is as bright as the light, as in Storm: HVT leaves them out. No text
# here has a line end in it: found whatever line endings the checkout has. Not reported
# upstream yet: remove once HVT has the fix.
usdcc_patch_hvt_source(hvt_engine "engine/si/lightingPrimSIBackend.cpp"
    "#include <pxr/imaging/hd/material.h>"
    "#include <pxr/imaging/hd/material.h>\n#include <pxr/imaging/hd/materialSchema.h>\n#include <pxr/imaging/hd/utils.h>"
    "return HdRetainedTypedSampledDataSource<HdMaterialNetworkMap>::New(networkMap);"
    "return HdRetainedTypedSampledDataSource<HdMaterialNetworkMap>::New(networkMap); }  if (name == HdMaterialSchema::GetSchemaToken() && isHighQualityRenderer) { HdMaterialNetworkMap networkMap; GetMaterialNetwork(path, *light, networkMap); return HdUtils::ConvertHdMaterialNetworkToHdMaterialSchema(networkMap);"
    "names.push_back(_tokens->materialNetworkMap);"
    "{ names.push_back(_tokens->materialNetworkMap); names.push_back(HdMaterialSchema::GetSchemaToken()); }"
    "dirtyLocators.insert(HdDataSourceLocator(_tokens->materialNetworkMap));"
    "dirtyLocators.insert(HdDataSourceLocator(_tokens->materialNetworkMap)); dirtyLocators.insert(HdMaterialSchema::GetDefaultLocator());"
    "node.parameters[HdLightTokens->shadowEnable] = light.HasShadow();"
    "node.parameters[HdLightTokens->shadowEnable] = light.HasShadow(); node.parameters[HdLightTokens->diffuse] = 3.14159265358979f; node.parameters[HdLightTokens->specular] = 3.14159265358979f;")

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
