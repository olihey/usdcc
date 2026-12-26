# Phase 0 of docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md (issue #187): does Autodesk's Hydra Viewport
# Toolbox (HVT) draw a stage into the viewport's kind of framebuffer, with depth, pick, and
# layer a Storm pass over another renderer, against our OpenUSD? A standalone project, not
# part of usdcc's build, so CI and releases don't change:
#
#   cmake -S tools/hvt_spike -B build/hvt-spike -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
#         -DUSD_INSTALL=<OpenUSD install> -DCMAKE_PREFIX_PATH=<Qt 6 prefix>
#   cmake --build build/hvt-spike
#   PXR_PLUGINPATH_NAME=<OpenUSD install>/plugin/usd build/hvt-spike/hvt_spike <output dir>
#
# Windows: -G "Visual Studio 17 2022" -A x64, CMAKE_PREFIX_PATH at a usdcc build's
# vcpkg_installed/x64-windows, then `cmake --build build/hvt-spike --config RelWithDebInfo
# --target hvt_spike`. The program lands in build/hvt-spike/RelWithDebInfo. To run it: OpenUSD's bin and lib and vcpkg's bin
# on PATH, PXR_PLUGINPATH_NAME as above, QT_PLUGIN_PATH at vcpkg's Qt6/plugins.
#
# Linux under WSL 2 (docs/LINUX_WSL.md): the Ninja line above with a usdcc build's
# vcpkg_installed/x64-linux-dynamic as the Qt prefix; run it with LD_LIBRARY_PATH at OpenUSD's and vcpkg's lib,
# QT_PLUGIN_PATH as on Windows, QT_QPA_PLATFORM=xcb, GALLIUM_DRIVER=d3d12 and
# MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA (else Mesa draws in software, or on the iGPU).
#
# HVT comes in through cmake/hvt, as in the app.
#
# Layers (docs/in-progress/VIEWPORT_LAYERS.md §9.1), one renderer at a time:
#
#   hvt_spike <output dir> layers 1 HdCyclesPlugin
#
# with the pack's plugin/usd on PXR_PLUGINPATH_NAME after OpenUSD's, and Python's library folder
# on the loader's path (DYLD_LIBRARY_PATH on macOS): the packs link it.
cmake_minimum_required(VERSION 3.26)
project(hvt_spike LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(USD_INSTALL "" CACHE PATH "The OpenUSD install usdcc builds with")
if(NOT USD_INSTALL)
    message(FATAL_ERROR "Pass -DUSD_INSTALL=<OpenUSD install>")
endif()
list(APPEND CMAKE_PREFIX_PATH "${USD_INSTALL}")
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "As usdcc")
endif()

find_package(OpenGL REQUIRED)
find_package(pxr CONFIG REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Gui OpenGL)

# HVT as usdcc takes it (cmake/hvt): a static library, with our fixes to it. Without the one for a
# renderer that has no resource registry, freeing a pass of Cycles crashes. Its files are
# found from the top of the repository, where the app's build has its project.
get_filename_component(PROJECT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_subdirectory("${PROJECT_SOURCE_DIR}/cmake/hvt" hvt EXCLUDE_FROM_ALL)

add_executable(hvt_spike main.cpp)
# HVT finds its shaders in a resource folder, by default beside the running program. The app
# would ship a copy; the spike reads the submodule's.
target_compile_definitions(hvt_spike PRIVATE HVT_SPIKE_RESOURCES="${USDCC_HVT_RESOURCES_DIR}"
                           HVT_SPIKE_DOME="${PROJECT_SOURCE_DIR}/resources/preview/hdri/newman_lobby_1k.hdr")
target_link_libraries(hvt_spike PRIVATE hvt hd hdx hdSt usdImaging usdImagingGL usdGeom usdLux hdsi hgi Qt6::Gui Qt6::OpenGL OpenGL::GL)
set_target_properties(hvt_spike PROPERTIES BUILD_RPATH "${USD_INSTALL}/lib")
