# FBX as a USD file format, through ufbx (docs/in-progress/MESH_IMPORT.md §8.1): a usdcc plugin with
# only a usd/ part, as the remote asset protocols are. ufbx (external/ufbx, v0.23.1, MIT or public
# domain) is compiled into it, so it needs no SDK and ships in the standard package, where
# Adobe's usdfbx can't (it links Autodesk's FBX SDK).
set(_ufbx "${PROJECT_SOURCE_DIR}/external/ufbx")
# ufbx on its own, as C++: the project enables no C, and ufbx compiles as either. Its
# warnings are its own: not usdcc's set (USDCC_NO_WARNINGS, cmake/modules/UsdccWarnings.cmake),
# and none of its own either.
add_library(usdcc_ufbx OBJECT "${_ufbx}/ufbx.c")
set_source_files_properties("${_ufbx}/ufbx.c" PROPERTIES LANGUAGE CXX)
target_compile_options(usdcc_ufbx PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")
set_target_properties(usdcc_ufbx PROPERTIES POSITION_INDEPENDENT_CODE ON USDCC_NO_WARNINGS ON AUTOMOC OFF)
usdcc_add_file_format(usdccFbx
    ID org.usdcc.fbx
    NAME "FBX"
    VERSION 1.0.0
    DESCRIPTION "Reads .fbx files as USD layers with ufbx, with their materials and embedded images."
    FORMAT_TYPE UsdccFbxFileFormat
    FORMAT_ID fbx
    EXTENSIONS fbx
    PACKAGE_RESOLVER UsdccFbxPackageResolver
    SOURCES src/fbx_file_format.cpp src/fbx_reader.cpp src/fbx_reader.h $<TARGET_OBJECTS:usdcc_ufbx>
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugins/fbx")
target_include_directories(usdccFbx SYSTEM PRIVATE "${_ufbx}")
# Its licence in the plugin's folder, as Jolt's is in physics_jolt's.
file(COPY "${_ufbx}/LICENSE" DESTINATION "${CMAKE_BINARY_DIR}/plugins/fbx/licenses/ufbx")
