# usdcc.core — cross-cutting types shared by the rest of the C++ tree.
#
# SHARED, unlike every other usdcc library: it holds process-wide state (the
# LogHub, docs/done/LOGGING.md §2.2) that the exe, the Python extension modules and
# later C++ plugins must all see as one instance. A static copy linked into
# each of those DLLs would give each its own hub.
add_library(usdcc_core SHARED
    include/usdcc/core/build_features.h
    include/usdcc/core/console_log_sink.h
    include/usdcc/core/core.h
    include/usdcc/core/export.h
    include/usdcc/core/file_log_sink.h
    include/usdcc/core/guarded.h
    include/usdcc/core/install_paths.h
    include/usdcc/core/log.h
    include/usdcc/core/mouse_binding.h
    include/usdcc/core/native_stream_capture.h
    include/usdcc/core/qt_text.h
    include/usdcc/core/settings.h
    include/usdcc/core/signal.h
    include/usdcc/core/terminate_log.h
    include/usdcc/core/toast.h
    include/usdcc/core/utf8_path.h
    include/usdcc/core/version.h
    include/usdcc/core/worker.h
    src/build_features.cpp
    src/console_log_sink.cpp
    src/file_log_sink.cpp
    src/install_paths.cpp
    src/log.cpp
    src/mouse_binding.cpp
    src/native_stream_capture.cpp
    src/settings.cpp
    src/terminate_log.cpp
)
# version.cpp, generated at build time (cmake/modules/UsdccVersion.cmake).
usdcc_add_version_source(usdcc_core)
target_include_directories(usdcc_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_definitions(usdcc_core PRIVATE USDCC_CORE_BUILD)
# The features this build has (docs/in-progress/BUILD_OPTIONS.md): buildFeatures() from the source
# usdcc_write_features() generated, and USDCC_FEATURE_<NAME>=0/1 for code that links this.
target_sources(usdcc_core PRIVATE "${CMAKE_BINARY_DIR}/generated/build_features.cpp")
target_compile_definitions(usdcc_core PUBLIC ${USDCC_FEATURE_DEFINITIONS})
set_target_properties(usdcc_core PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# Windows has no rpath: copy usdcc_core.dll, and the other usdcc libraries named,
# next to every binary that loads them (the exe, the test executables, the .pyd
# modules). Elsewhere the build-tree rpath CMake sets by default finds them. A
# second copy in another folder is harmless: Windows uses the DLL of that name
# already loaded, so a process has one instance.
function(usdcc_deploy_core_library target)
    if(WIN32)
        # On every build, not after linking `target`: changing a DLL often doesn't
        # relink what uses it, which would leave a stale copy beside it.
        set(_commands COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>")
        set(_libraries usdcc_core ${ARGN})
        # usdcc_usd loads usdcc_assets (docs/in-progress/REMOTE_ASSETS.md), and it libcurl and zlib.
        # vcpkg's own copy step only follows the program's direct dependencies. pugixml
        # is the WebDAV protocol's: OpenUSD loads a plugin's library with plain
        # LoadLibraryW, which doesn't look beside it, so what it needs goes here too.
        if("usdcc_usd" IN_LIST _libraries AND NOT "usdcc_assets" IN_LIST _libraries)
            list(APPEND _libraries usdcc_assets)
        endif()
        if("usdcc_assets" IN_LIST _libraries)
            foreach(_imported CURL::libcurl ZLIB::ZLIB pugixml::shared)
                if(TARGET ${_imported})
                    list(APPEND _commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${_imported}>"
                         "$<TARGET_FILE_DIR:${target}>")
                endif()
            endforeach()
        endif()
        foreach(_library ${_libraries})
            list(APPEND _commands COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${_library}>"
                 "$<TARGET_FILE_DIR:${target}>")
        endforeach()
        add_custom_target(${target}_copy_libraries ${_commands} VERBATIM)
        add_dependencies(${target}_copy_libraries ${_libraries})
        add_dependencies(${target} ${target}_copy_libraries)
        # One copy step after another: several targets share an output folder
        # (the test programs, the Python modules), and in a parallel build two
        # steps copying the same DLL there at once fail on the locked file.
        get_property(_previous GLOBAL PROPERTY USDCC_LAST_COPY_LIBRARIES_TARGET)
        if(_previous)
            add_dependencies(${target}_copy_libraries ${_previous})
        endif()
        set_property(GLOBAL PROPERTY USDCC_LAST_COPY_LIBRARIES_TARGET ${target}_copy_libraries)
    endif()
endfunction()

# A static library of Qt resources (.qrc), for a DLL to link. Something in the DLL
# has to call Q_INIT_RESOURCE, which is also what pulls them in from the library.
function(usdcc_add_resources target)
    add_library(${target} STATIC ${ARGN})
    set_target_properties(${target} PROPERTIES AUTORCC ON POSITION_INDEPENDENT_CODE ON LINKER_LANGUAGE CXX)
    target_link_libraries(${target} PRIVATE Qt6::Core)
endfunction()

# A usdcc library that plugins and the Python modules link: a DLL with its
# functions exported (docs/done/PLUGINS.md §3.2). Data has to be marked (core/export.h).
function(usdcc_export_library target)
    set_target_properties(${target} PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
    if(MSVC)
        # A class marked for export (a Q_OBJECT class, for its staticMetaObject,
        # which the generated list leaves out) has its vtables exported twice:
        # by the class's dllexport and by WINDOWS_EXPORT_ALL_SYMBOLS's list, which
        # includes them. The linker warns (LNK4197, "export specified multiple
        # times") and uses the first; both name the same symbol, so nothing is
        # wrong. Neither can go (the list can't be filtered, and the marking is
        # what exports the meta-objects), so the warning is turned off here.
        target_link_options(${target} PRIVATE /IGNORE:4197)
    endif()
    # USD's headers ask for the release Python import library in every
    # configuration, as for the app (src/cpp/app/CMakeLists.txt).
    if(Python3_LIBRARY AND EXISTS "${Python3_LIBRARY}")
        target_link_libraries(${target} PRIVATE "${Python3_LIBRARY}")
    endif()
endfunction()
