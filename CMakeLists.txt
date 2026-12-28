cmake_minimum_required(VERSION 3.21)

# Toolchain must be set before project(); default to the vendored vcpkg
# submodule unless the caller already supplied one (e.g. a CI cache).
if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE
        "${CMAKE_SOURCE_DIR}/external/vcpkg/scripts/buildsystems/vcpkg.cmake"
        CACHE STRING "Vcpkg toolchain file")
endif()

# Ports only macOS needs a changed build of (a patched Qt, docs/MACOS.md), beside
# vcpkg-configuration.json's cmake/ports, whose files are in every platform's build.
if(CMAKE_HOST_APPLE)
    list(APPEND VCPKG_OVERLAY_PORTS "${CMAKE_SOURCE_DIR}/cmake/ports-macos")
endif()

# The oldest macOS a build runs on (docs/MACOS.md), before project() reads it. The same
# as tools/_common.py's MACOS_DEPLOYMENT_TARGET, which OpenUSD is built with, and
# cmake/triplets', which vcpkg's packages are.
if(CMAKE_HOST_APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS version")
endif()

# The version comes from the release's tag (docs/RELEASE.md §2).
include("${CMAKE_SOURCE_DIR}/cmake/modules/UsdccVersion.cmake")
project(usdcc VERSION ${USDCC_VERSION_NUMBER} LANGUAGES CXX)
if(USDCC_VERSION_RELEASE)
    message(STATUS "usdcc ${USDCC_VERSION_RELEASE}, a release build")
else()
    message(STATUS "usdcc ${USDCC_VERSION_NUMBER}, a development build")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE
        "RelWithDebInfo"
        CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
    # OpenUSD is built once, in Release (/MD, _ITERATOR_DEBUG_LEVEL=0), and used
    # by every configuration of usdcc. Its API passes std::vector/std::string
    # across the DLL boundary (e.g. UsdImagingGLEngine::SetSelected(const
    # SdfPathVector&)), so the app must share its STL layout and heap. A stock
    # Debug build (/MDd, _ITERATOR_DEBUG_LEVEL=2) does not: std::vector gains a
    # debug-proxy pointer, so USD reads our vectors with the wrong layout and
    # hits an access violation on *every* launch (usually swallowed, sometimes
    # fatal) — see docs/PLAN.md §6 item 28. So all configurations use the release
    # CRT with iterator debugging off. "Debug" still means no optimisation and
    # full symbols; it just doesn't get MSVC's debug-STL/heap checks.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
    add_compile_definitions(_ITERATOR_DEBUG_LEVEL=0)
    # Unoptimised, a file instantiating templates for every USD value type
    # (value_type_info.cpp) has more sections than an object file allows by
    # default (C1128).
    add_compile_options(/bigobj)
    # Leaves an inline function out of an object file that needs no copy of it. An export
    # list (WINDOWS_EXPORT_ALL_SYMBOLS, usdcc_export_library()) names every function of every
    # object file, so without this usdcc_usd_ui has more exports than the 65,535 a DLL can
    # hold (LNK1189). A Visual Studio project from CMake 3.31 gets the option as MSBuild's
    # default. One from CMake 4.5 doesn't, and Ninja never does.
    add_compile_options(/Zc:inline)
    # PDBs for Release too, so a crash dump of it names usdcc's own frames
    # (tools/analyze_crash.py). They don't change the code: /OPT:REF and
    # /OPT:ICF restore what /DEBUG turns off by default.
    add_compile_options($<$<CONFIG:Release>:/Zi>)
    add_link_options($<$<CONFIG:Release>:/DEBUG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    # C++ exceptions, without /EHsc's "extern C functions never throw": a C++
    # plugin's entry points are extern "C" and may throw, and the app catches
    # that and fails the plugin (docs/PLUGIN_SDK.md). Under /EHsc that's
    # undefined behaviour (warning C4297 in the plugin).
    string(REPLACE "/EHsc" "/EHs" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    # Build in parallel. /MP compiles a target's files at once; MSBuild's
    # multi-tool task does the same across projects, sharing one limit (the
    # core count) between them, so building several projects at a time
    # (`cmake --build --parallel`, as tools/build.py does, or Visual Studio)
    # doesn't start cores x cores compilers.
    add_compile_options(/MP)
    set(CMAKE_VS_GLOBALS "UseMultiToolTask=true" "EnforceProcessCountAcrossBuilds=true")
    # The same goes for Qt and Qt Advanced Docking System: Qt hands ownership
    # of objects across its DLL boundary (e.g. setLayout(new QHBoxLayout) is
    # deleted from inside Qt), so they must be on the same CRT heap as the app.
    # vcpkg's *Debug* Qt/ADS DLLs use the debug CRT, so link their Release
    # builds in every configuration (done below, right after find_package()
    # has created those imported targets).
    set(USDCC_LINK_RELEASE_QT ON)
endif()

if(WIN32)
    # windows.h's min/max macros (pulled in transitively by Qt) corrupt any
    # std::min/std::max usage in headers compiled afterward — including
    # OpenUSD's — with cryptic syntax errors. NOMINMAX suppresses them.
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(APPLE)
    # Apple deprecated OpenGL in macOS 10.14 and warns at every call. The viewport
    # still presents through it there (docs/MACOS.md).
    add_compile_definitions(GL_SILENCE_DEPRECATION)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/modules")

# Sanitizers, when asked for (USDCC_SANITIZE, docs/in-progress/STABILITY.md): before any target.
include(UsdccSanitizers)

# The Qt found below has cmake/ports-macos' patches, or the configure stops here: a build
# that shares another checkout's vcpkg_installed doesn't build it (docs/MACOS.md §2).
if(CMAKE_HOST_APPLE)
    include(UsdccOverlayPorts)
    usdcc_check_overlay_ports("${CMAKE_SOURCE_DIR}/cmake/ports-macos")
endif()

# OpenGL component: only needed for QOpenGLFunctions_1_1 (legacy
# immediate-mode drawing), used by HydraViewportWindow to render M5's gizmo
# overlays directly into the same Compatibility-profile GL context Storm
# already requires (see docs/PLAN.md milestone M5/M3). Svg: the Outliner's
# prim icons, rendered with QSvgRenderer (docs/done/PRIM_ICONS.md); no SVG
# plugins are needed for that. Test: only for the tests (key presses that go
# through the shortcut map, QTest::keyClick). Network and WebSockets: rooms of
# usdcc_peers and the page they serve to guests (docs/done/PEERS.md §13). Not Qt HTTP
# Server, Charts or any other module that is GPL-3.0 only: the release is
# BSD-3-Clause (docs/RELEASE.md §6), and tools/deploy.py fails a deploy that has one.
find_package(Qt6 REQUIRED COMPONENTS Widgets OpenGL Svg Test Network WebSockets)
find_package(qtadvanceddocking-qt6 CONFIG REQUIRED)
find_package(QtNodes CONFIG REQUIRED)
# Jolt Physics, the first physics backend (docs/done/PHYSICS.md). Its Debug build
# has the debug CRT, as vcpkg's Qt does, so it is mapped to Release below too.
find_package(Jolt CONFIG REQUIRED)
# HTTP and XML for remote assets (docs/in-progress/REMOTE_ASSETS.md §12). Mapped to Release
# below too: pugixml passes std::string across its DLL's boundary.
find_package(CURL REQUIRED)
# zlib, which curl brings: the .zip of a stage package (docs/in-progress/STAGE_PACKAGE.md §3).
find_package(ZLIB REQUIRED)
find_package(pugixml CONFIG REQUIRED)
# Peers' keys and encryption (docs/done/PEERS.md §6).
find_package(unofficial-sodium CONFIG REQUIRED)

if(USDCC_LINK_RELEASE_QT)
    # Only Qt, ADS, QtNodes, Jolt, curl, pugixml and libsodium: other imported targets (e.g. USD's TBB) don't
    # have a Release/Debug pair to choose between.
    get_directory_property(_usdcc_imported IMPORTED_TARGETS)
    foreach(_target IN LISTS _usdcc_imported)
        if(_target MATCHES "^(Qt6::|ads::|QtNodes::|Jolt::|CURL::|ZLIB::|pugixml::|pugixml$|unofficial-sodium::)")
            set_property(TARGET ${_target} PROPERTY MAP_IMPORTED_CONFIG_DEBUG "RELEASE;RELWITHDEBINFO;MINSIZEREL")
        endif()
    endforeach()
    # Jolt in a Debug build (docs/done/PHYSICS.md §7 item 3), two fixes:
    # - Its target adds NDEBUG for $<CONFIG:Release,...>, and with Debug mapped
    #   to Release that matches our Debug build too: assert() would be off in
    #   everything that links Jolt. So that definition is dropped.
    # - Without NDEBUG, Jolt's headers turn its asserts on (JPH_DEBUG, then
    #   JPH_ENABLE_ASSERTS), which changes its classes' layout (Mutex 80 -> 88
    #   bytes, PhysicsSystem 1344 -> 1440) from the Release DLL's, and
    #   VerifyJoltVersionID() doesn't notice: it is computed before the asserts
    #   are switched on. JPH_NO_DEBUG keeps the headers as the DLL was built.
    get_target_property(_usdcc_jolt_definitions Jolt::Jolt INTERFACE_COMPILE_DEFINITIONS)
    list(FILTER _usdcc_jolt_definitions EXCLUDE REGEX "NDEBUG")
    set_property(TARGET Jolt::Jolt PROPERTY INTERFACE_COMPILE_DEFINITIONS ${_usdcc_jolt_definitions} JPH_NO_DEBUG)
endif()

# QWindowKit: frameless window + custom title bar (usdcc::ui::MainWindow's
# title bar). Vendored as a git submodule because vcpkg has no port for it.
# Static and Widgets-only (no Quick, examples, tests or install), and without
# its system-theme "style agent" — usdcc has one fixed dark theme.
set(QWINDOWKIT_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(QWINDOWKIT_BUILD_WIDGETS ON CACHE BOOL "" FORCE)
set(QWINDOWKIT_BUILD_QUICK OFF CACHE BOOL "" FORCE)
set(QWINDOWKIT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QWINDOWKIT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(QWINDOWKIT_INSTALL OFF CACHE BOOL "" FORCE)
set(QWINDOWKIT_ENABLE_STYLE_AGENT OFF CACHE BOOL "" FORCE)
add_subdirectory(external/qwindowkit EXCLUDE_FROM_ALL)

# pybind11's headers only (pybind11::headers), built with OpenUSD's Python
# (UsdccPython.cmake). Its own Python search stays off: it would take whichever
# Python CMake finds first, the newest on the machine, and define targets for it.
set(PYBIND11_NOPYTHON ON)
find_package(pybind11 REQUIRED)

# OpenUSD is provided externally (see docs/PLAN.md, "Technical Requirements"):
# pass -DUSD_INSTALL=<path-to-usd-install> to point at a custom OpenUSD build.
# REQUIRED: usdcc::ui::ViewPanel (usdcc_ui, needed by every panel and thus by
# the whole app) unconditionally requires usdcc::usd::Stage/StageManager as of
# docs/PLAN.md §6's "ViewPanel: mandatory Stage association" — there is no
# longer a meaningful "app shell builds without USD_INSTALL" mode (retiring
# that milestone-M0 property).
#
# USD's imaging targets (e.g. garch) reference OpenGL::GL, so it must already
# be findable before pxrConfig.cmake sets up USD's own imported targets.
find_package(OpenGL)
find_package(USD REQUIRED)
# Where it was actually found, which is what the build compiles and links against.
message(STATUS "OpenUSD ${PXR_VERSION} found at ${pxr_DIR}")
if(USDCC_LINK_RELEASE_QT)
    # USD's targets link Python3::Python, which in Debug is a python3XY_d.lib when
    # the Python has one (an install with its debug binaries).
    # The interpreter is OpenUSD's release Python, so anything resolved from the
    # debug one (whatever a library later on the link line alone needs, such as
    # pybind11's list conversion) would run in a second Python that never started:
    # an assert, in a dialog, and a hang if nobody sees it. So release, always.
    foreach(_target Python3::Python Python3::Module)
        if(TARGET ${_target})
            set_property(TARGET ${_target} PROPERTY MAP_IMPORTED_CONFIG_DEBUG "RELEASE;RELWITHDEBINFO;MINSIZEREL;")
        endif()
    endforeach()
endif()
# Autodesk's Hydra Viewport Toolbox, against the OpenUSD just found: the `hvt` target
# (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md). Through a directory of ours, which keeps its CMake
# defaults from applying to usdcc (cmake/hvt/CMakeLists.txt).
add_subdirectory(cmake/hvt)
include(UsdccPython)
if(APPLE AND USDCC_PYTHON_FOUND)
    # A prebuilt OpenUSD links @rpath/libpython (tools/ci/relocate_usd.py): found through
    # the programs' rpaths, wherever this machine's Python is.
    get_filename_component(_usdcc_python_libdir "${USDCC_PYTHON_LIBRARY}" DIRECTORY)
    list(APPEND CMAKE_BUILD_RPATH "${_usdcc_python_libdir}")
endif()
# Whatever calls find_package(Python) from here on, as Shiboken6's and PySide6's
# CMake files do (src/cpp/ui/python), gets OpenUSD's Python. Left to itself it
# takes the newest Python on the machine, and its headers with it.
if(USDCC_PYTHON_FOUND)
    # With forward slashes: pxrConfig.cmake's path has Windows' own, which
    # FindPython doesn't take.
    file(TO_CMAKE_PATH "${USDCC_PYTHON_EXECUTABLE}" Python_EXECUTABLE)
endif()
# PySide6 and shiboken6 as tools/build_pyside.py builds them, against vcpkg's
# Qt for OpenUSD's Python (docs/done/SCRIPTING.md §8). Without them the usdcc.ui
# module isn't built and scripts can't make panels; everything else works.
set(USDCC_PYSIDE_DIR "${CMAKE_SOURCE_DIR}/external/pyside-install"
    CACHE PATH "PySide6/shiboken6 built against vcpkg's Qt (tools/build_pyside.py)")
if(EXISTS "${USDCC_PYSIDE_DIR}/PySide6/__init__.py" AND EXISTS "${USDCC_PYSIDE_DIR}/shiboken6/__init__.py")
    set(USDCC_PYSIDE_FOUND TRUE)
    message(STATUS "PySide6 for usdcc: ${USDCC_PYSIDE_DIR}")
else()
    set(USDCC_PYSIDE_FOUND FALSE)
    message(STATUS "PySide6 for usdcc: none in ${USDCC_PYSIDE_DIR} (run tools/build_pyside.py); "
                   "usdcc.ui and Python-made panels are disabled")
endif()
include(UsdccRuff)
include(UsdccUv)
include(UsdccDebugpy)
include(UsdccStubs)
# The installer on Windows, and updates (docs/done/UPDATES.md).
include(UsdccVelopack)

# The usdcc Python package lives in build/python/usdcc: the compiled modules
# (usd.pyd, ...) are built there, and this copies the pure-Python files from
# src/python/usdcc next to them. The embedded interpreter puts build/python on
# sys.path (docs/done/SCRIPTING.md §3.1).
set(USDCC_PYTHON_PACKAGE_ROOT "${CMAKE_BINARY_DIR}/python")
file(GLOB _usdcc_python_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/python/usdcc/*.py")
add_custom_target(
    usdcc_python_package ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "${USDCC_PYTHON_PACKAGE_ROOT}/usdcc"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_usdcc_python_sources} "${USDCC_PYTHON_PACKAGE_ROOT}/usdcc"
    # `packaging`, for the plugins' requirements (docs/done/PLUGINS.md §3.10), and `jinja2`
    # with `markupsafe`, for usdGenSchema (docs/done/SCHEMAS.md §12).
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/src/python/usdcc/_vendor"
            "${USDCC_PYTHON_PACKAGE_ROOT}/usdcc/_vendor"
    # What a new plugin starts from (docs/done/VSCODE.md §6.2).
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/src/python/usdcc/_templates"
            "${USDCC_PYTHON_PACKAGE_ROOT}/usdcc/_templates"
    SOURCES ${_usdcc_python_sources}
    VERBATIM)

# Qt's `emit`/`signals`/`slots` keyword macros collide with OpenUSD's own TBB
# headers (oneapi/tbb/profiling.h declares `event::emit()`), which every Qt
# translation unit that touches a pxr header ends up including. So our code
# spells them Q_EMIT/Q_SIGNALS/Q_SLOTS. Set here, after the vendored QWindowKit,
# so only usdcc's own targets get it.
add_compile_definitions(QT_NO_KEYWORDS)

# What a C++ plugin has to have been built with (docs/done/PLUGINS.md §3.2).
if(WIN32 AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
    set(USDCC_BUILT_FOR_PLATFORM "windows-arm64")
elseif(WIN32)
    set(USDCC_BUILT_FOR_PLATFORM "windows-x64")
elseif(APPLE)
    set(USDCC_BUILT_FOR_PLATFORM "macos-${CMAKE_SYSTEM_PROCESSOR}")
else()
    set(USDCC_BUILT_FOR_PLATFORM "linux-${CMAKE_SYSTEM_PROCESSOR}")
endif()
set(USDCC_BUILT_FOR_COMPILER "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
set(USDCC_BUILT_FOR_QT "${Qt6_VERSION}")
set(USDCC_BUILT_FOR_USD "${PXR_VERSION}")
set(USDCC_BUILT_FOR_USDCC "${PROJECT_VERSION}")
include(UsdccPlugin)

# Precompiled headers for the libraries whose files almost all include OpenUSD
# and Qt: parsing those was ~90% of a file's compile time (cmake/pch/*.h say
# what may go in them). Off checks that every file still includes what it uses.
option(USDCC_USE_PCH "Precompile the OpenUSD/Qt headers of the main libraries and tests" ON)
function(usdcc_precompile_headers target header)
    if(USDCC_USE_PCH)
        target_precompile_headers(${target} PRIVATE "${CMAKE_SOURCE_DIR}/cmake/pch/${header}")
    endif()
endfunction()

# Features a build may leave out (docs/in-progress/BUILD_OPTIONS.md): USDCC_BUILD_<NAME> each. Off,
# the feature isn't compiled or deployed, and the app refuses its plugin ids from any folder.
include(UsdccFeatures)
# USDCC_BUILD_RTX_PLUGIN was RTX Render's option: a value given for it, or changed since the
# last configure, still sets USDCC_BUILD_RTX_RENDER, with a note to use the new name.
if(DEFINED USDCC_BUILD_RTX_PLUGIN AND NOT "${USDCC_BUILD_RTX_PLUGIN}" STREQUAL "${_USDCC_RTX_PLUGIN_SEEN}")
    message(DEPRECATION "USDCC_BUILD_RTX_PLUGIN is now USDCC_BUILD_RTX_RENDER (docs/in-progress/BUILD_OPTIONS.md)")
    set(USDCC_BUILD_RTX_RENDER ${USDCC_BUILD_RTX_PLUGIN} CACHE BOOL "" FORCE)
    set(_USDCC_RTX_PLUGIN_SEEN "${USDCC_BUILD_RTX_PLUGIN}" CACHE INTERNAL "")
endif()
usdcc_feature(VIEWPORT_BROADCAST LABEL "Viewport Broadcast" DEFAULT ON
    DOC "Viewport Broadcast: a viewport on a web page (docs/done/VIEWPORT_BROADCAST.md)"
    PLUGINS org.usdcc.viewport-broadcast FOLDERS viewport_broadcast)
usdcc_feature(UV_VIEW LABEL "UV View" DEFAULT ON
    DOC "UV View: a mesh's UVs laid out flat in the Primvars panel (docs/done/PRIMVAR_VIEWER.md)"
    PLUGINS org.usdcc.uv-view FOLDERS uv_view)
usdcc_feature(HTTP LABEL "HTTP assets" DEFAULT ON
    DOC "Stages and assets from http:// and https:// (docs/done/HTTP_RESOLVER.md)"
    PLUGINS org.usdcc.http-assets FOLDERS http)
usdcc_feature(WEBDAV LABEL "WebDAV assets" DEFAULT ON
    DOC "Stages and assets from WebDAV servers (docs/done/WEBDAV_RESOLVER.md)"
    PLUGINS org.usdcc.webdav-assets FOLDERS webdav)
usdcc_feature(S3 LABEL "S3 assets" DEFAULT ON
    DOC "Stages and assets from S3 buckets (docs/done/S3_RESOLVER.md)"
    PLUGINS org.usdcc.s3-assets FOLDERS s3)
usdcc_feature(ASSETSERVER LABEL "Asset server" DEFAULT ON
    DOC "Stages and assets from the libraries of a usdcc asset server (docs/in-progress/ASSET_SERVER.md)"
    PLUGINS org.usdcc.assetserver FOLDERS assetserver)
usdcc_feature(FBX LABEL "FBX files" DEFAULT ON
    DOC "Reading .fbx files with ufbx, for File > Import (docs/done/MESH_IMPORT.md)"
    PLUGINS org.usdcc.fbx FOLDERS fbx)
usdcc_feature(PHYSICS_JOLT LABEL "Jolt Physics" DEFAULT ON
    DOC "Rigid body simulation with Jolt (docs/done/PHYSICS.md)"
    PLUGINS org.usdcc.physics-jolt FOLDERS physics_jolt)
usdcc_feature(VRAY_RENDER LABEL "V-Ray Render" DEFAULT ON
    DOC "The V-Ray render view, a Python plugin: deployed or not (docs/done/VRAY_RENDER.md)"
    PLUGINS org.usdcc.vray-render FOLDERS vray_render)
usdcc_feature(BLENDER_MESH_TOOLS LABEL "Blender mesh tools" DEFAULT ON
    DOC "Mesh operations on Blender's BMesh, GPL-linked (docs/done/BLENDER_MESH_TOOLS.md)"
    PLUGINS org.usdcc.blender-mesh-tools FOLDERS blender_mesh_tools)
# In the app, not a plugin: off, usdcc has no update check, no Help > Check for Updates and no
# Settings > Updates, and doesn't link Velopack (the launcher and installer still do).
usdcc_feature(UPDATES LABEL "Updates" DEFAULT ON
    DOC "Checking for, downloading and installing new releases (docs/done/UPDATES.md)")
# In the app too: off, usdcc downloads no packs, and has no Packs in View > Plugins and no
# --install-packs. A pack that is in its folder all the same is still loaded.
usdcc_feature(PACKS LABEL "Packs" DEFAULT ON
    DOC "Optional packs downloaded in the app, such as renderers (docs/in-progress/USD_PLUGINS.md)")
# In the app too: off, usdcc makes no pipe, and has no Settings > Python > Editors.
usdcc_feature(EDITOR_LINK LABEL "Editor link" DEFAULT ON
    DOC "Editors, such as VS Code, running scripts in usdcc through a local pipe (docs/done/VSCODE.md)")
# In the app too: off, usdcc listens for no AI client, and has no Settings > AI and no --mcp.
usdcc_feature(MCP LABEL "MCP server" DEFAULT ON
    DOC "AI clients, such as Claude Code, looking at usdcc over HTTP on this machine (docs/in-progress/MCP.md)")
usdcc_feature(RTX_RENDER LABEL "RTX Render" DEFAULT OFF
    DOC "The native RTX Render view, Windows with NVIDIA's SDKs (docs/done/RTX_RENDER.md)"
    PLUGINS org.usdcc.rtx-render FOLDERS rtx_render)
usdcc_write_features()

# Where a build puts what the app finds beside bin/ when deployed (plugins/, as
# usdcc::core::installRoot() looks for them) and what a program has beside it
# (node-web): in the macOS bundle both are Contents/Resources, since only programs
# belong in Contents/MacOS. Generator expressions: the usdcc target comes later.
if(APPLE)
    set(USDCC_APP_INSTALL_ROOT "$<TARGET_BUNDLE_CONTENT_DIR:usdcc>/Resources")
    set(USDCC_APP_PROGRAM_DATA_DIR "$<TARGET_BUNDLE_CONTENT_DIR:usdcc>/Resources")
else()
    set(USDCC_APP_INSTALL_ROOT "$<TARGET_FILE_DIR:usdcc>/..")
    set(USDCC_APP_PROGRAM_DATA_DIR "$<TARGET_FILE_DIR:usdcc>")
endif()

add_subdirectory(src/cpp/core)
add_subdirectory(src/cpp/assets)
# Rooms and channels between usdcc instances, programs and browsers (docs/done/PEERS.md).
add_subdirectory(src/cpp/peers)
add_subdirectory(src/cpp/tools)
# A stage's sounds: decoding and mixing (docs/in-progress/AUDIO_IMPLEMENTATION.md).
add_subdirectory(src/cpp/audio)
add_subdirectory(src/cpp/video)
add_subdirectory(src/cpp/usd)
add_subdirectory(src/cpp/ui)
add_subdirectory(src/cpp/plugin_sdk)
add_subdirectory(src/cpp/scripting)
# The MCP server for AI clients (docs/in-progress/MCP.md).
if(USDCC_BUILD_MCP)
    add_subdirectory(src/cpp/mcp)
endif()
add_subdirectory(src/cpp/app)
# usdcc_node.exe beside usdcc.exe: renders with nobody at the machine
# (docs/in-progress/RENDER_NODE.md).
add_subdirectory(src/cpp/node)
# usdcc.exe at the top of a deploy, which starts bin\usdcc.exe; what the installer's
# shortcuts start and Velopack runs (docs/done/UPDATES.md §3).
if(WIN32 AND USDCC_VELOPACK_FOUND)
    add_subdirectory(src/cpp/launcher)
endif()
add_subdirectory(src/plugins/cpp_example)
# A primvar visualizer as a plugin (docs/done/PRIMVAR_VISUALIZERS.md §8).
add_subdirectory(src/plugins/curve_normals_example)
# The protocols of remote assets (docs/in-progress/REMOTE_ASSETS.md §11): usdcc plugins with only
# a usd/ part, each a resolver library on usdcc_assets. After the app, which they are
# copied beside, as shipped plugins are.
if(USDCC_BUILD_HTTP)
    add_subdirectory(src/plugins/http)
endif()
if(USDCC_BUILD_WEBDAV)
    add_subdirectory(src/plugins/webdav)
endif()
if(USDCC_BUILD_S3)
    add_subdirectory(src/plugins/s3)
endif()
if(USDCC_BUILD_ASSETSERVER)
    add_subdirectory(src/plugins/assetserver)
endif()
# FBX files (docs/done/MESH_IMPORT.md §8.1): a usdcc plugin with only a usd/ part, a file
# format with ufbx compiled in.
if(USDCC_BUILD_FBX)
    add_subdirectory(src/plugins/fbx)
endif()
# Viewport Broadcast: a viewport on a web page, through a room of usdcc_peers
# (docs/done/VIEWPORT_BROADCAST.md). Bundled and enabled, like Jolt Physics.
if(USDCC_BUILD_VIEWPORT_BROADCAST)
    add_subdirectory(src/plugins/viewport_broadcast)
endif()
# UV View: the Primvars panel's UV tab (docs/done/PRIMVAR_VIEWER.md §18). Bundled and enabled.
if(USDCC_BUILD_UV_VIEW)
    add_subdirectory(src/plugins/uv_view)
endif()
# Jolt Physics, the physics backend, bundled and enabled (docs/done/PHYSICS.md §4.1).
if(USDCC_BUILD_PHYSICS_JOLT)
    add_subdirectory(src/plugins/physics_jolt)
endif()

if(USDCC_BUILD_BLENDER_MESH_TOOLS)
    add_subdirectory(src/plugins/blender_mesh_tools)
    add_dependencies(usdcc blender_mesh_tools)
endif()

option(USDCC_RTX_GPU_TESTS "Register explicit RTX/CUDA GPU acceptance tests" OFF)
if(USDCC_RTX_GPU_TESTS AND NOT USDCC_BUILD_RTX_RENDER)
    message(FATAL_ERROR "USDCC_RTX_GPU_TESTS requires USDCC_BUILD_RTX_RENDER=ON and the native SDK")
endif()
if(USDCC_BUILD_RTX_RENDER)
    add_subdirectory(src/plugins/rtx_render_native)
endif()

option(USDCC_BUILD_TESTS "Build the usdcc_tests executable and register it with CTest" ON)
if(USDCC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Set here (rather than left to whoever opens the generated .sln) so it
# survives every CMake reconfigure instead of reverting to CMakePredefinedTargets.
set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT usdcc)

# Last, once every target exists: keep each build's PDBs and binaries.
include(UsdccSymbols)
usdcc_archive_symbols()
# And run AUTOMOC again when Python or an option changes which headers a target has.
include(UsdccAutogenState)
usdcc_autogen_state()
# And the compiler warnings, for each target of usdcc's own (docs/in-progress/BUILD_OPTIONS.md).
include(UsdccWarnings)
usdcc_apply_warnings()
