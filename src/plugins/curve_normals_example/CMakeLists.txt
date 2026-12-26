# An example C++ plugin that adds a primvar visualizer (docs/done/PRIMVAR_VISUALIZERS.md §8). Inside
# the app's build, the targets and variables are already there. To build it on its own, against a
# deployed app's SDK, as for the C++ example (docs/PLUGIN_SDK.md §2):
#     cmake -DUsdccPlugin_DIR=<deploy>/sdk -DUSD_INSTALL=<path>
#           -DCMAKE_PREFIX_PATH=<the app's vcpkg_installed/triplet> <this folder>
cmake_minimum_required(VERSION 3.21)
if(NOT TARGET usdcc::plugin_sdk)
    project(usdcc_curve_normals_example LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(UsdccPlugin REQUIRED)
endif()

usdcc_add_plugin(curve_normals_example
    ID org.usdcc.curve-normals-example
    NAME "Curve Normals Example"
    VERSION 1.0.0
    DESCRIPTION "An example C++ plugin: viewports draw the normals of basis curves as lines."
    SOURCES src/plugin.cpp src/curve_normals.cpp)
