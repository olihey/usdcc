# FBX as a USD file format, through ufbx (docs/MESH_IMPORT.md §8.1): a usdcc plugin with only
# a usd/ part, as the remote asset protocols are. ufbx (external/ufbx, v0.23.1, MIT or public
# domain) is compiled into it, so it needs no SDK and ships in the standard package, where
# Adobe's usdfbx can't (it links Autodesk's FBX SDK).
set(_ufbx "${PROJECT_SOURCE_DIR}/external/ufbx")
usdcc_add_file_format(usdccFbx
    ID org.usdcc.fbx
    NAME "FBX"
    VERSION 1.0.0
    DESCRIPTION "Reads .fbx files as USD layers with ufbx, with their materials and embedded images."
    FORMAT_TYPE UsdccFbxFileFormat
    FORMAT_ID fbx
    EXTENSIONS fbx
    PACKAGE_RESOLVER UsdccFbxPackageResolver
    SOURCES fbx_file_format.cpp fbx_reader.cpp fbx_reader.h "${_ufbx}/ufbx.c"
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugins/fbx")
target_include_directories(usdccFbx PRIVATE "${_ufbx}")
# As C++: the project enables no C, and ufbx compiles as either. Its warnings are its own.
set_source_files_properties("${_ufbx}/ufbx.c" PROPERTIES LANGUAGE CXX
    COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>")
# Its licence in the plugin's folder, as Jolt's is in physics_jolt's.
file(COPY "${_ufbx}/LICENSE" DESTINATION "${CMAKE_BINARY_DIR}/plugins/fbx/licenses/ufbx")
