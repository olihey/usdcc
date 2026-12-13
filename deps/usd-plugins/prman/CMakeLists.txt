# hdPrman and the rest of OpenUSD's third_party/renderman, built on their own
# against an installed OpenUSD (deps/usd-plugins/prman.py).
#
# third_party/renderman is part of OpenUSD's own CMake build: it uses its macros
# (pxr_plugin()) and links OpenUSD's libraries by target name. This project sets
# that build up as OpenUSD's top-level CMakeLists.txt does, with
#   USD_SOURCE   the OpenUSD checkout, at the commit the install was built from
# and with OpenUSD's libraries taken from the install (pxrConfig.cmake gives them
# as imported targets of the same names), so only RenderMan's targets are built.
# The options that change what RenderMan's code is built with are given as the
# install was built: MaterialX on, OSL off, Python on.

cmake_minimum_required(VERSION 3.27)
project(usdcc_prman CXX C)

if(NOT USD_SOURCE OR NOT EXISTS "${USD_SOURCE}/third_party/renderman/CMakeLists.txt")
    message(FATAL_ERROR "Pass -DUSD_SOURCE=<an OpenUSD checkout with third_party/renderman>")
endif()

# OpenUSD's libraries, from the install (on CMAKE_PREFIX_PATH), before OpenUSD's
# own package lookup: that finds the same dependencies, in the same install.
find_package(pxr CONFIG REQUIRED)

# OpenUSD's macros expect PROJECT_SOURCE_DIR to be the OpenUSD checkout.
set(PROJECT_SOURCE_DIR "${USD_SOURCE}")
list(APPEND CMAKE_MODULE_PATH
    "${USD_SOURCE}/cmake/defaults"
    "${USD_SOURCE}/cmake/modules"
    "${USD_SOURCE}/cmake/macros")

set(PXR_BUILD_PRMAN_PLUGIN ON CACHE BOOL "" FORCE)
set(PXR_ENABLE_MATERIALX_SUPPORT ON CACHE BOOL "" FORCE)
set(PXR_ENABLE_OSL_SUPPORT OFF CACHE BOOL "" FORCE)
set(PXR_ENABLE_PYTHON_SUPPORT ON CACHE BOOL "" FORCE)
set(PXR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PXR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PXR_BUILD_TUTORIALS OFF CACHE BOOL "" FORCE)
set(PXR_BUILD_USDVIEW OFF CACHE BOOL "" FORCE)
set(PXR_BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
# What RenderMan doesn't use: not looked for.
foreach(option PXR_BUILD_OPENIMAGEIO_PLUGIN PXR_BUILD_OPENCOLORIO_PLUGIN PXR_BUILD_EMBREE_PLUGIN
        PXR_BUILD_ALEMBIC_PLUGIN PXR_BUILD_DRACO_PLUGIN PXR_ENABLE_OPENVDB_SUPPORT
        PXR_ENABLE_PTEX_SUPPORT PXR_ENABLE_HDF5_SUPPORT PXR_ENABLE_PRECOMPILED_HEADERS)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach()

include(Options)
include(ProjectDefaults)
include(Packages)
include(CXXDefaults)
add_definitions(${_PXR_CXX_DEFINITIONS})
set(CMAKE_CXX_FLAGS "${_PXR_CXX_FLAGS} ${CMAKE_CXX_FLAGS}")
include(Public)

pxr_toplevel_prologue()
add_subdirectory("${USD_SOURCE}/third_party/renderman" renderman)

# oslc writes the folders of the build into each shader it compiles (a comment,
# and %filename hints for its debugger), and RenderMan's, whose lib/osl/include
# has stdosl.h: the installed ones name none of them.
file(TO_CMAKE_PATH "${RENDERMAN_LOCATION}" renderman_folder)
string(REGEX REPLACE "/+$" "" renderman_folder "${renderman_folder}")
if(NOT renderman_folder)
    message(FATAL_ERROR "Pass -DRENDERMAN_LOCATION=<a RenderMan Pro Server install>")
endif()
install(CODE "
    file(GLOB_RECURSE shaders \"\${CMAKE_INSTALL_PREFIX}/*.oso\")
    foreach(shader \${shaders})
        file(READ \"\${shader}\" text)
        string(REPLACE \"${USD_SOURCE}/\" \"OpenUSD/\" text \"\${text}\")
        string(REPLACE \"${CMAKE_BINARY_DIR}/\" \"build/\" text \"\${text}\")
        string(REPLACE \"${renderman_folder}/\" \"RenderMan/\" text \"\${text}\")
        file(WRITE \"\${shader}\" \"\${text}\")
    endforeach()
")

# The pack is off until usdcc is given a RenderMan (it goes in plugin/prman, as
# Arnold's in plugin/arnold): this file, at its top, is what PXR_PLUGINPATH_NAME
# names then, and leads OpenUSD to the plugins in it.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.json"
    "{\n    \"Includes\": [\"plugin/usd/*/resources/\", \"lib/usd/*/resources/\"]\n}\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.json" DESTINATION .)
