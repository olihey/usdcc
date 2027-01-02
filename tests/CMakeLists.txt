# Three test executables on a tiny in-repo harness (test_harness.h/.cpp) rather
# than GoogleTest, so they need no extra dependency. Run them through CTest
# (`ctest -C RelWithDebInfo`) or directly, optionally with a name filter as the
# first argument.
#   usdcc_tests    — headless tests for the non-UI logic (tools, undo, stage
#                    change notices, value-type classification, ...).
#   usdcc_ui_tests — widget tests (UI scale, log panel, collapsing side
#                    panels), which need a full QApplication;
#                    CTest runs them on Qt's offscreen platform.
add_executable(usdcc_tests
    test_harness.h
    test_harness.cpp
    test_main.cpp
    applied_schemas_test.cpp
    schema_info_test.cpp
    schema_library_test.cpp
    prim_selection_test.cpp
    selection_cover_test.cpp
    categorizer_spike_test.cpp
    composition_arcs_test.cpp
    create_prim_test.cpp
    create_stage_test.cpp
    damaged_files_test.cpp
    dependencies_test.cpp
    stage_package_test.cpp
    asset_path_sites_test.cpp
    asset_path_actions_test.cpp
    dependency_files.h
    final_render_test.cpp
    render_pass_test.cpp
    viewport_setup_test.cpp
    render_network_test.cpp
    node_test.cpp
    theme_css_test.cpp
    layer_stack_test.cpp
    shader_node_catalog_test.cpp
    mdl_module_test.cpp
    shade_graph_test.cpp
    layered_layout_test.cpp
    shade_actions_test.cpp
    shade_imaging_test.cpp
    shading_preview_test.cpp
    hvt_resources_test.cpp
    log_bridges_test.cpp
    log_capture_test.cpp
    log_test.cpp
    signal_test.cpp
    qt_text_test.cpp
    worker_test.cpp
    exception_nets_test.cpp
    move_tool_test.cpp
    orbit_camera_test.cpp
    stage_camera_test.cpp
    validation_run_test.cpp
    stage_diff_test.cpp
    validation_profile_test.cpp
    viewport_grid_test.cpp
    viewport_overlays_test.cpp
    viewport_visualizers_test.cpp
    viewport_lights_test.cpp
    viewport_cameras_test.cpp
    prim_move_test.cpp
    prim_delete_test.cpp
    batch_edits_test.cpp
    prim_text_test.cpp
    prim_copy_test.cpp
    variant_flatten_test.cpp
    primvar_colors_test.cpp
    material_primvars_filter_test.cpp
    primvar_edit_test.cpp
    outline_hulls_test.cpp
    element_picking_test.cpp
    element_tools_test.cpp
    primvar_info_test.cpp
    primvar_visualizers_test.cpp
    curve_normals_example_test.cpp
    ../src/plugins/curve_normals_example/src/curve_normals.cpp
    property_categorizer_test.cpp
    renderer_hints_test.cpp
    relationship_targets_test.cpp
    rotate_tool_test.cpp
    scene_bounds_test.cpp
    scene_counts_test.cpp
    selection_undo_test.cpp
    settings_test.cpp
    usd_runtime_info_test.cpp
    usd_file_formats_test.cpp
    mesh_import_test.cpp
    file_drop_test.cpp
    color_management_test.cpp
    shade_connections_test.cpp
    stage_changes_test.cpp
    stage_time_test.cpp
    time_imaging_test.cpp
    stage_names_test.cpp
    stage_sync_spike_test.cpp
    stage_sync_test.cpp
    undo_manager_test.cpp
    usda_syntax_test.cpp
    value_convert_test.cpp
    value_type_info_test.cpp
    variant_actions_test.cpp
    version_test.cpp
    install_paths_test.cpp
    release_check_test.cpp
    ${CMAKE_SOURCE_DIR}/src/cpp/app/src/release_check.cpp
    view_panel_registry_test.cpp
    xform_math_test.cpp
    xform_stack_test.cpp
    xform_target_test.cpp
    anim_edit_test.cpp
    anim_paste_test.cpp
    audio_timeline_test.cpp
    audio_tracks_test.cpp
)
# The sounds' timeline against the picture's (audio_timeline_test.cpp).
target_link_libraries(usdcc_tests PRIVATE usdcc_audio)
target_link_libraries(usdcc_tests PRIVATE usdcc_tools usdcc_usd usdcc_usd_ui Qt6::Core)
# The version check (docs/done/UPDATES.md §9), which is the app's.
target_include_directories(usdcc_tests PRIVATE "${CMAKE_SOURCE_DIR}/src/cpp/app/include")
# The curve normals example plugin's visualizer (docs/done/PRIMVAR_VISUALIZERS.md §8).
target_include_directories(usdcc_tests PRIVATE "${CMAKE_SOURCE_DIR}/src/plugins/curve_normals_example/src")
# usdcc_node (docs/in-progress/RENDER_NODE.md): its arguments, trust and keys, and the program
# itself.
target_link_libraries(usdcc_tests PRIVATE usdcc_node_core)
target_compile_definitions(usdcc_tests PRIVATE USDCC_NODE_EXE="$<TARGET_FILE:usdcc_node>")
add_dependencies(usdcc_tests usdcc_node)
# docs/done/PHYSICS.md: the phase 0 spike drives Jolt directly; the physics tests use the
# plugin's backend library (Jolt's DLL is copied beside them at the end of this file).
# A feature left out of the build (docs/in-progress/BUILD_OPTIONS.md) takes its tests with it.
# The index of optional packs (docs/in-progress/USD_PLUGINS.md §10), the app's too.
if(USDCC_BUILD_PACKS)
    target_sources(usdcc_tests PRIVATE pack_index_test.cpp ${CMAKE_SOURCE_DIR}/src/cpp/app/src/pack_index.cpp)
endif()
if(USDCC_BUILD_UV_VIEW)
    target_sources(usdcc_tests PRIVATE uv_layout_test.cpp)
    target_link_libraries(usdcc_tests PRIVATE usdcc_uv_view_core)
endif()
if(USDCC_BUILD_PHYSICS_JOLT)
    target_sources(usdcc_tests PRIVATE physics_spike_test.cpp physics_test.cpp physics_bake_joints_test.cpp)
    target_link_libraries(usdcc_tests PRIVATE Jolt::Jolt usdcc_physics_jolt_backend)
endif()
target_compile_definitions(usdcc_tests PRIVATE USDCC_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/test_data")
# The FBX file format (docs/done/MESH_IMPORT.md §8.1), registered by test_main.cpp as the
# app's plugin manager registers it.
if(USDCC_BUILD_FBX)
    target_compile_definitions(usdcc_tests PRIVATE USDCC_TESTS_FBX_DIR="${CMAKE_BINARY_DIR}/plugins/fbx/usd")
    add_dependencies(usdcc_tests usdccFbx)
endif()
usdcc_precompile_headers(usdcc_tests ui_pch.h)

add_executable(usdcc_ui_tests
    test_harness.h
    test_settings.h
    test_harness.cpp
    ui_test_main.cpp
    about_dialog_test.cpp
    deferred_refresh_test.cpp
    usd_runtime_dialog_test.cpp
    attributes_primvar_groups_test.cpp
    primvar_commands_test.cpp
    asset_path_menu_test.cpp
    primvars_panel_test.cpp
    attributes_prim_path_test.cpp
    attributes_rename_test.cpp
    attributes_tab_test.cpp
    attributes_right_edge_test.cpp
    attributes_transform_section_test.cpp
    attributes_bounding_volume_test.cpp
    busy_panel_test.cpp
    close_stage_test.cpp
    composition_edit_test.cpp
    create_menu_test.cpp
    selection_menu_test.cpp
    current_stage_test.cpp
    dependencies_panel_test.cpp
    dope_sheet_test.cpp
    curve_editor_test.cpp
    anim_panels_cache_test.cpp
    navigation_test.cpp
    playblast_test.cpp
    video_writer_test.cpp
    validation_panel_test.cpp
    stage_diff_panel_test.cpp
    validation_fix_test.cpp
    dependency_files.h
    layer_editor_test.cpp
    log_panel_test.cpp
    outliner_icons_test.cpp
    outliner_context_menu_test.cpp
    prim_clipboard_test.cpp
    outliner_drag_test.cpp
    viewport_file_drop_test.cpp
    file_drop_targets_test.cpp
    prim_drop_test.cpp
    arc_convert_test.cpp
    flatten_actions_test.cpp
    outliner_names_test.cpp
    outliner_single_root_test.cpp
    outliner_scale_test.cpp
    outliner_scroll_test.cpp
    prim_tree_dialog_test.cpp
    property_row_test.cpp
    value_clipboard_test.cpp
    value_paste_test.cpp
    property_sheet_refresh_test.cpp
    asset_path_test.cpp
    asset_picker_test.cpp
    asset_browser_view_test.cpp
    private_stage_test.cpp
    thumbnail_render_test.cpp
    thumbnails_test.cpp
    import_options_panel_test.cpp
    assets_test_server.h
    assets_test_server.cpp
    asset_activity_test.cpp
    asset_servers_editor_test.cpp
    prim_tree_filter_test.cpp
    recent_files_test.cpp
    relationship_editor_test.cpp
    render_view_panel_test.cpp
    render_settings_panel_test.cpp
    scale_controller_test.cpp
    schema_pills_test.cpp
    schema_explorer_test.cpp
    material_editor_test.cpp
    save_stage_shortcut_test.cpp
    settings_ui_test.cpp
    themes_test.cpp
    shader_connections_ui_test.cpp
    add_shade_input_ui_test.cpp
    session_store_test.cpp
    side_panel_test.cpp
    timeline_test.cpp
    audio_playback_test.cpp
    toast_test.cpp
    toolbar_height_test.cpp
    usda_completion_test.cpp
    usda_view_test.cpp
    variant_editor_test.cpp
    view_panel_layout_test.cpp
    view_panel_options_test.cpp
    viewport_display_test.cpp
    aov_picture_test.cpp
    color_ui_test.cpp
    renderer_settings_test.cpp
    viewport_layers_panel_test.cpp
    viewport_renderer_panel_test.cpp
    exclusive_renderers_test.cpp
    viewport_hud_test.cpp
    viewport_layers_test.cpp
    viewport_reset_test.cpp
    viewport_stage_setup_test.cpp
    renderer_command_dialog_test.cpp
    viewport_frames_test.cpp
    viewport_delete_test.cpp
    panel_maximizer_test.cpp
    peers_panel_test.cpp
    shared_stages_test.cpp
    package_stage_dialog_test.cpp
    render_queue_test.cpp
    workspace_test.cpp
)
target_link_libraries(usdcc_ui_tests PRIVATE QtNodes::QtNodes)
target_compile_definitions(usdcc_ui_tests PRIVATE USDCC_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/test_data")
target_link_libraries(usdcc_ui_tests PRIVATE usdcc_usd_ui Qt6::Test)
# audio_playback_test.cpp makes an audio output up. usdcc_usd_ui has a copy of these static
# libraries inside: a test that calls audio::decode() or audio::makeDevice() links a second
# miniaudio, whose globals AddressSanitizer reports as an odr-violation on Linux, before any
# test runs. Such a test goes into usdcc_audio_tests, or leaves the call out on Linux, as
# video_writer_test.cpp does.
target_link_libraries(usdcc_ui_tests PRIVATE usdcc_audio usdcc_video)
if(USDCC_BUILD_PHYSICS_JOLT)
    target_sources(usdcc_ui_tests PRIVATE physics_timeline_test.cpp)
    target_link_libraries(usdcc_ui_tests PRIVATE usdcc_physics_jolt_backend)
endif()
if(USDCC_BUILD_VIEWPORT_BROADCAST)
    target_sources(usdcc_ui_tests PRIVATE viewport_broadcast_test.cpp)
    target_link_libraries(usdcc_ui_tests PRIVATE usdcc_viewport_broadcast_ui)
endif()
if(USDCC_BUILD_UV_VIEW)
    target_sources(usdcc_ui_tests PRIVATE uv_view_test.cpp)
    target_link_libraries(usdcc_ui_tests PRIVATE usdcc_uv_view_ui)
endif()
# The render queue server and its web page (docs/in-progress/RENDER_NODE.md §4.4, §4.5).
target_link_libraries(usdcc_ui_tests PRIVATE usdcc_node_core)
target_compile_definitions(usdcc_ui_tests PRIVATE USDCC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Saving through the asset picker to WebDAV servers inside the test program
# (asset_picker_save_test.cpp), and sharing a stage on one (shared_stages_server_test.cpp): the protocol plugin, registered at start, and the server's sockets.
# Only with WebDAV in the build (docs/in-progress/BUILD_OPTIONS.md).
if(USDCC_BUILD_WEBDAV)
    target_sources(usdcc_ui_tests PRIVATE asset_answers_test.cpp asset_picker_save_test.cpp shared_stages_server_test.cpp
                                          package_stage_server_test.cpp thumbnails_server_test.cpp)
    target_compile_definitions(usdcc_ui_tests PRIVATE USDCC_UI_TESTS_WEBDAV_PROTOCOL_DIR="${CMAKE_BINARY_DIR}/plugins/webdav/usd")
    add_dependencies(usdcc_ui_tests usdccWebDavProtocol)
endif()
if(WIN32)
    target_link_libraries(usdcc_ui_tests PRIVATE ws2_32)
endif()
usdcc_precompile_headers(usdcc_ui_tests ui_pch.h)

#   usdcc_python_tests — the embedded Python (docs/done/SCRIPTING.md). Its own
#                    executable because Python can only be started once per
#                    process; python_test_main.cpp starts it for every test.

add_executable(usdcc_python_tests
    test_harness.h
    test_harness.cpp
    python_test_main.cpp
    assets_python_test.cpp
    primvars_python_test.cpp
    pack_store_test.cpp
    package_environment_test.cpp
    plugin_manager_test.cpp
    plugin_native_test.cpp
    plugin_tab_test.cpp
    python_app_test.cpp
    python_bindings_test.cpp
    mesh_import_python_test.cpp
    python_peers_test.cpp
    schema_generator_test.cpp
    schema_editor_test.cpp
    python_runtime_test.cpp
    script_editor_panel_test.cpp
    session_test.cpp
    app_stub_test.cpp
    startup_scripts_test.cpp
    validation_python_test.cpp
    stage_diff_python_test.cpp
    audio_tracks_python_test.cpp
    outline_hulls_python_test.cpp
    stage_package_python_test.cpp
    viewport_camera_test.cpp
    viewport_renderer_python_test.cpp
    mdl_python_test.cpp
    python_test_app.h
)
# usdcc_send_to brings usdcc_scripting_ui, usdcc_scripting_app and usdcc_scripting: named
# before it as well, they would be on the link line twice, which Apple's linker warns about.
target_link_libraries(usdcc_python_tests PRIVATE usdcc_send_to)
# What a start does with the packs before there is a plugin manager (pack_store_test.cpp).
target_link_libraries(usdcc_python_tests PRIVATE usdcc_app_core)
# And with usdcc_node, which loads the app's packs.
target_compile_definitions(usdcc_python_tests PRIVATE USDCC_NODE_EXE="$<TARGET_FILE:usdcc_node>")
add_dependencies(usdcc_python_tests usdcc_node)
target_compile_definitions(usdcc_python_tests PRIVATE USDCC_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/test_data" USDCC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Installing an optional pack (docs/in-progress/USD_PLUGINS.md §10): the app's installer, here
# because it unpacks with usdcc's Python.
if(USDCC_BUILD_PACKS)
    target_sources(usdcc_python_tests PRIVATE pack_installer_test.cpp app_packs_test.cpp
        ${CMAKE_SOURCE_DIR}/src/cpp/app/src/app_packs.cpp
        ${CMAKE_SOURCE_DIR}/src/cpp/app/src/pack_installer.cpp ${CMAKE_SOURCE_DIR}/src/cpp/app/include/usdcc/app/pack_installer.h
        ${CMAKE_SOURCE_DIR}/src/cpp/app/src/pack_index.cpp)
    target_include_directories(usdcc_python_tests PRIVATE "${CMAKE_SOURCE_DIR}/src/cpp/app/include")
    target_link_libraries(usdcc_python_tests PRIVATE Qt6::Network)
endif()

# A C++ plugin for plugin_native_test.cpp, with a DLL of its own beside it.
set(_usdcc_test_plugins "${CMAKE_CURRENT_BINARY_DIR}/plugins")
usdcc_add_plugin(usdcc_test_plugin
    ID test.native
    NAME "Native Test"
    VERSION 1.0.0
    SOURCES test_plugin/test_plugin.cpp
    OUTPUT_DIR "${_usdcc_test_plugins}/test_native")
add_library(usdcc_test_plugin_helper SHARED test_plugin/helper.cpp)
set_target_properties(
    usdcc_test_plugin_helper
    PROPERTIES PREFIX ""  # usdcc_test_plugin_helper.so, as the test names it (not lib...)
               RUNTIME_OUTPUT_DIRECTORY "$<1:${_usdcc_test_plugins}/test_native/bin/${USDCC_BUILT_FOR_PLATFORM}>"
               LIBRARY_OUTPUT_DIRECTORY "$<1:${_usdcc_test_plugins}/test_native/bin/${USDCC_BUILT_FOR_PLATFORM}>")
target_link_libraries(usdcc_test_plugin PRIVATE usdcc_test_plugin_helper)
# Plugin libraries built for another plugin Host, and for none, which the app refuses
# (usdcc/plugin/plugin.h). Copied into place by the test, as the helper is.
foreach(_host none old)
    add_library(usdcc_test_plugin_host_${_host} MODULE test_plugin/old_host.cpp)
    set_target_properties(
        usdcc_test_plugin_host_${_host}
        PROPERTIES PREFIX ""
                   RUNTIME_OUTPUT_DIRECTORY "$<1:${_usdcc_test_plugins}/test_native/bin/${USDCC_BUILT_FOR_PLATFORM}>"
                   LIBRARY_OUTPUT_DIRECTORY "$<1:${_usdcc_test_plugins}/test_native/bin/${USDCC_BUILT_FOR_PLATFORM}>")
    add_dependencies(usdcc_python_tests usdcc_test_plugin_host_${_host})
endforeach()
target_compile_definitions(usdcc_test_plugin_host_old PRIVATE USDCC_TEST_HOST_VERSION=0)
add_dependencies(usdcc_python_tests usdcc_test_plugin)
target_compile_definitions(usdcc_python_tests PRIVATE USDCC_TEST_PLUGINS="${_usdcc_test_plugins}")
target_link_libraries(usdcc_python_tests PRIVATE usdcc_plugin_sdk)
if(USDCC_BUILD_PHYSICS_JOLT)
    target_link_libraries(usdcc_python_tests PRIVATE usdcc_physics_jolt_backend)
endif()
target_link_libraries(usdcc_python_tests PRIVATE Qt6::Test)
# The MCP server (docs/in-progress/MCP.md).
if(USDCC_BUILD_MCP)
    target_sources(usdcc_python_tests PRIVATE mcp_server_test.cpp)
    target_link_libraries(usdcc_python_tests PRIVATE usdcc_mcp Qt6::Network)
endif()
if(USDCC_BUILD_EDITOR_LINK)
    target_sources(usdcc_python_tests PRIVATE editor_link_test.cpp editor_debug_test.cpp)
    target_link_libraries(usdcc_python_tests PRIVATE Qt6::Network)
endif()
if(TARGET blender_mesh_tools)
    add_executable(usdcc_blender_mesh_benchmark blender_mesh_benchmark.cpp)
    target_link_libraries(usdcc_blender_mesh_benchmark PRIVATE usdcc_blender_mesh_conversion)
    if(WIN32)
        target_link_libraries(usdcc_blender_mesh_benchmark PRIVATE psapi)
    endif()
    if(Python3_LIBRARY AND EXISTS "${Python3_LIBRARY}")
        target_link_libraries(usdcc_blender_mesh_benchmark PRIVATE "${Python3_LIBRARY}")
    endif()
    usdcc_deploy_core_library(usdcc_blender_mesh_benchmark usdcc_usd usdcc_tools usdcc_ui usdcc_peers usdcc_render usdcc_usd_ui)
    usdcc_deploy_python(usdcc_blender_mesh_benchmark)
    target_sources(usdcc_python_tests PRIVATE blender_mesh_plugin_test.cpp blender_mesh_conversion_test.cpp blender_mesh_operations_test.cpp)
    target_link_libraries(usdcc_python_tests PRIVATE usdcc_blender_mesh_conversion)
    target_compile_definitions(usdcc_python_tests PRIVATE
        USDCC_BLENDER_MESH_PLUGIN="${CMAKE_BINARY_DIR}/plugins/blender_mesh_tools")
    add_dependencies(usdcc_python_tests blender_mesh_tools)
endif()

target_sources(usdcc_python_tests PRIVATE rtx_native_stage_test.cpp
    rtx_native_navigation_test.cpp
    rtx_native_panel_test.cpp
    ../src/plugins/rtx_render_native/src/stage_bridge.cpp
    ../src/plugins/rtx_render_native/src/navigation.cpp
    ../src/plugins/rtx_render_native/src/runtime_identity.cpp
    ../src/plugins/rtx_render_native/src/rtx_panel.cpp
    ../src/plugins/rtx_render_native/src/rtx_final.cpp
    rtx_native_final_test.cpp)
target_include_directories(usdcc_python_tests PRIVATE ../src/plugins/rtx_render_native/src)
if(TARGET rtx_render_native)
    target_sources(usdcc_python_tests PRIVATE rtx_native_plugin_test.cpp)
    target_compile_definitions(usdcc_python_tests PRIVATE
        USDCC_NATIVE_RTX_PLUGIN="${CMAKE_BINARY_DIR}/plugins/rtx_render_native")
    add_dependencies(usdcc_python_tests rtx_render_native)
endif()
target_compile_definitions(usdcc_python_tests PRIVATE USDCC_TEST_HAS_PYSIDE=$<BOOL:${USDCC_PYSIDE_FOUND}>)
# Python-made panels need the usdcc.ui module, which needs PySide6.
if(TARGET usdcc_ui_python)
    target_sources(usdcc_python_tests PRIVATE plugin_extensions_test.cpp plugin_reload_test.cpp python_panels_test.cpp
                                              render_view_panel_python_test.cpp)
    if(USDCC_BUILD_VRAY_RENDER)
        target_sources(usdcc_python_tests PRIVATE vray_render_plugin_test.cpp vray_shader_nodes_test.cpp)
    endif()
    target_compile_definitions(usdcc_python_tests PRIVATE USDCC_EXAMPLE_PLUGINS="${CMAKE_SOURCE_DIR}/src/plugins")
    add_dependencies(usdcc_python_tests usdcc_ui_python)
endif()

foreach(_usdcc_test usdcc_tests usdcc_ui_tests usdcc_python_tests)
    # Same reason as the app (see src/cpp/app/CMakeLists.txt): USD's headers ask
    # for the release Python import library in every configuration.
    if(Python3_LIBRARY AND EXISTS "${Python3_LIBRARY}")
        target_link_libraries(${_usdcc_test} PRIVATE "${Python3_LIBRARY}")
    endif()
    usdcc_deploy_core_library(${_usdcc_test} usdcc_usd usdcc_tools usdcc_ui usdcc_peers usdcc_render usdcc_usd_ui)
    # OpenUSD's Python DLL rather than vcpkg's (see UsdccPython.cmake).
    usdcc_deploy_python(${_usdcc_test})
    if(NOT _usdcc_test STREQUAL "usdcc_ui_tests")
        add_test(NAME ${_usdcc_test} COMMAND ${_usdcc_test})
    endif()
endforeach()

# Logging while the process ends (log_exit_test.cpp): a program of its own, as it's the static
# destructors after main() that it tests.
add_executable(usdcc_log_exit_test log_exit_test.cpp)
target_link_libraries(usdcc_log_exit_test PRIVATE usdcc_core)
usdcc_deploy_core_library(usdcc_log_exit_test)
add_test(NAME usdcc_log_exit_test COMMAND usdcc_log_exit_test)
set_tests_properties(usdcc_log_exit_test PROPERTIES TIMEOUT 60)

# usdcc_ui_tests, the longest of the tests, in shards that ctest -j runs at once: each takes every
# Nth test (test_harness.cpp) and has a settings folder of its own (ui_test_main.cpp).
set(USDCC_UI_TEST_SHARDS 4 CACHE STRING "how many ctest tests usdcc_ui_tests is split into")
set(_usdcc_ui_test_shards "")
foreach(_shard RANGE 1 ${USDCC_UI_TEST_SHARDS})
    add_test(NAME usdcc_ui_tests_${_shard} COMMAND usdcc_ui_tests --shard=${_shard}/${USDCC_UI_TEST_SHARDS})
    list(APPEND _usdcc_ui_test_shards usdcc_ui_tests_${_shard})
endforeach()

# No window ever appears; the widgets still lay out and paint.
set_tests_properties(${_usdcc_ui_test_shards} usdcc_python_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

if(WIN32)
    # USD's DLLs and plugins aren't next to the executables; Qt's are (vcpkg's
    # applocal step), except for Debug, which links the release Qt (see the
    # top-level CMakeLists.txt) — so its bin dir goes on PATH too, along with
    # its platform plugins for the offscreen UI tests.
    set(_usdcc_test_env
        "PATH=path_list_prepend:${USD_INSTALL}/bin"
        "PATH=path_list_prepend:${USD_INSTALL}/lib"
        "PXR_PLUGINPATH_NAME=set:${USD_INSTALL}/plugin/usd")
    set(_usdcc_ui_test_env ${_usdcc_test_env})
    if(_VCPKG_INSTALLED_DIR)
        set(_usdcc_vcpkg_dir "${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        list(APPEND _usdcc_test_env "PATH=path_list_prepend:${_usdcc_vcpkg_dir}/bin")
        list(APPEND _usdcc_ui_test_env "PATH=path_list_prepend:${_usdcc_vcpkg_dir}/bin"
             "QT_QPA_PLATFORM_PLUGIN_PATH=set:${_usdcc_vcpkg_dir}/Qt6/plugins/platforms"
             # Qt's image plugins: the viewport broadcast writes JPEG (qjpeg.dll), which the
             # app has beside it and the tests don't.
             "QT_PLUGIN_PATH=set:${_usdcc_vcpkg_dir}/Qt6/plugins")
    endif()
    set_tests_properties(usdcc_tests PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_test_env}")
    set_tests_properties(${_usdcc_ui_test_shards} usdcc_python_tests PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_ui_test_env}")
    set_target_properties(
        usdcc_tests usdcc_ui_tests usdcc_python_tests
        PROPERTIES
            VS_DEBUGGER_ENVIRONMENT
            "PATH=${USD_INSTALL}/bin;${USD_INSTALL}/lib;%PATH%\nPXR_PLUGINPATH_NAME=${USD_INSTALL}/plugin/usd")
else()
    # USD's plugins, and its libraries for whatever the executables' rpath
    # doesn't reach (docs/LINUX_WSL.md). Not the libraries on macOS, where the rpaths
    # reach them all: DYLD_LIBRARY_PATH replaces the system's own libraries by name
    # too, and ImageIO with OpenUSD's libpng crashes drawing an emoji (docs/MACOS.md).
    set(_usdcc_test_env "PXR_PLUGINPATH_NAME=set:${USD_INSTALL}/plugin/usd")
    if(NOT APPLE)
        list(APPEND _usdcc_test_env "LD_LIBRARY_PATH=path_list_prepend:${USD_INSTALL}/lib")
    endif()
    set_tests_properties(usdcc_tests ${_usdcc_ui_test_shards} usdcc_python_tests
                         PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_test_env}")
endif()

# The schema tests again, with a codeless schema library registered at startup
# (docs/done/SCHEMAS.md).
add_test(NAME usdcc_schema_info COMMAND usdcc_tests schema_info)
get_test_property(usdcc_tests ENVIRONMENT_MODIFICATION _usdcc_schema_info_env)
set_tests_properties(usdcc_schema_info PROPERTIES ENVIRONMENT_MODIFICATION
    "${_usdcc_schema_info_env};PXR_PLUGINPATH_NAME=path_list_append:${CMAKE_SOURCE_DIR}/test_data/schemas/usdccTestSchemas")
# And the tests of what USD's own types have in the app, with that library in the place of a
# USD plugin pack's: a release runs all tests with the optional packs installed.
foreach(_filter create_catalog schema_library_delete)
    add_test(NAME usdcc_pack_schema_${_filter} COMMAND usdcc_tests ${_filter})
    set_tests_properties(usdcc_pack_schema_${_filter} PROPERTIES ENVIRONMENT_MODIFICATION
        "${_usdcc_schema_info_env};PXR_PLUGINPATH_NAME=path_list_append:${CMAKE_SOURCE_DIR}/test_data/schemas/usdccTestSchemas")
endforeach()
# The viewport setups again, with usdcc's own schema registered as the app does it
# (docs/done/VIEWPORT_IN_STAGE.md §3.4): usdcc_tests runs them without.
add_test(NAME usdcc_viewport_schema COMMAND usdcc_tests viewport_setup)
set_tests_properties(usdcc_viewport_schema PROPERTIES
    ENVIRONMENT "USDCC_TEST_VIEWPORT_SCHEMA=${CMAKE_SOURCE_DIR}/resources/schemas/usdccViewport"
    ENVIRONMENT_MODIFICATION "${_usdcc_schema_info_env}")
# And the Schemas panel's Apply to Them, which needs a codeless API registered.
add_test(NAME usdcc_ui_schema_adopt COMMAND usdcc_ui_tests schema_explorer_adopt)
get_test_property(usdcc_ui_tests_1 ENVIRONMENT_MODIFICATION _usdcc_ui_schema_env)
set_tests_properties(usdcc_ui_schema_adopt PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" ENVIRONMENT_MODIFICATION
    "${_usdcc_ui_schema_env};PXR_PLUGINPATH_NAME=path_list_append:${CMAKE_SOURCE_DIR}/test_data/schemas/usdccTestSchemas")
# And the Create menu and the prim icons with it, as usdcc_pack_schema_* above.
foreach(_filter create_menu_entries prim_icons_every)
    add_test(NAME usdcc_ui_pack_schema_${_filter} COMMAND usdcc_ui_tests ${_filter})
    set_tests_properties(usdcc_ui_pack_schema_${_filter} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" ENVIRONMENT_MODIFICATION
        "${_usdcc_ui_schema_env};PXR_PLUGINPATH_NAME=path_list_append:${CMAKE_SOURCE_DIR}/test_data/schemas/usdccTestSchemas")
endforeach()
# And what the panel says of a schema its library no longer has, and Delete Library:
# the test registers a copy of that library itself, to rewrite and delete its files.
add_test(NAME usdcc_ui_schema_removed COMMAND usdcc_ui_tests schema_explorer_removed)
set_tests_properties(usdcc_ui_schema_removed PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;USDCC_TEST_SCHEMA_REMOVED=1"
    ENVIRONMENT_MODIFICATION "${_usdcc_ui_schema_env}")

# Qt's plugins beside the test programs, as the app has them (src/cpp/app/CMakeLists.txt):
# ctest points Qt at vcpkg's folder, but a test program started by hand, or from Visual
# Studio, has only its own folder, and stops at "no Qt platform plugin could be
# initialized". The windows and offscreen platforms; the JPEG plugin and libjpeg (the
# viewport broadcast writes JPEG); the Schannel TLS plugin. One step for the folder the
# programs share, so no two copy the same file at once.
if(WIN32)
    set(_usdcc_qt_bin "$<TARGET_FILE_DIR:Qt6::Core>")
    set(_usdcc_qt_plugins "${_usdcc_qt_bin}/../Qt6/plugins")
    set(_usdcc_tests_dir "$<TARGET_FILE_DIR:usdcc_ui_tests>")
    add_custom_target(usdcc_tests_qt_plugins
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_usdcc_tests_dir}/platforms"
                "${_usdcc_tests_dir}/imageformats" "${_usdcc_tests_dir}/tls"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_usdcc_qt_plugins}/platforms/qwindows.dll" "${_usdcc_qt_plugins}/platforms/qoffscreen.dll"
            "${_usdcc_tests_dir}/platforms/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_usdcc_qt_plugins}/imageformats/qjpeg.dll" "${_usdcc_tests_dir}/imageformats/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_usdcc_qt_bin}/jpeg62.dll" "${_usdcc_tests_dir}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_usdcc_qt_plugins}/tls/qschannelbackend.dll" "${_usdcc_tests_dir}/tls/"
        COMMENT "Deploying Qt's plugins beside the test programs"
        VERBATIM)
    foreach(_qt_test usdcc_tests usdcc_ui_tests usdcc_python_tests usdcc_blender_mesh_benchmark)
        if(TARGET ${_qt_test})
            add_dependencies(${_qt_test} usdcc_tests_qt_plugins)
        endif()
    endforeach()
endif()

# A focused entry with the same clean Qt/USD runtime environment as the app tests.
if(TARGET blender_mesh_tools)
    # Direct C ABI calls in conversion tests need the private backend at startup.
    add_custom_target(blender_mesh_test_runtime
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${USDCC_BLENDER_MESH_ROOT}/bin" "$<TARGET_FILE_DIR:usdcc_python_tests>"
        VERBATIM)
    add_dependencies(usdcc_python_tests blender_mesh_test_runtime)
    add_dependencies(usdcc_blender_mesh_benchmark blender_mesh_test_runtime)
    add_test(NAME usdcc_blender_mesh_plugin COMMAND usdcc_python_tests blender_mesh_native_plugin)
    add_test(NAME usdcc_blender_mesh_conversion COMMAND usdcc_python_tests blender_mesh_conversion)
    add_test(NAME usdcc_blender_mesh_operations COMMAND usdcc_python_tests blender_mesh_operations)
    get_test_property(usdcc_python_tests ENVIRONMENT_MODIFICATION _blender_test_environment)
    set_tests_properties(usdcc_blender_mesh_plugin usdcc_blender_mesh_conversion usdcc_blender_mesh_operations PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "${_blender_test_environment}")
    add_test(NAME usdcc_blender_mesh_build_tools
        COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/blender_mesh_build_test.py")
    add_test(NAME usdcc_blender_mesh_package_tools
        COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/blender_mesh_package_test.py")
endif()

# The release side of the optional packs (docs/in-progress/USD_PLUGINS.md §10): the folder usdcc
# installs, its archive and the index, in Python as the tools are.
if(USDCC_PYTHON_EXECUTABLE)
    add_test(NAME usdcc_pack_tools COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/pack_tools_test.py")
    # Cycles' shader nodes as USD definitions (docs/done/CYCLES_NODES.md §3), as the cycles pack writes them.
    add_test(NAME usdcc_cycles_shaders COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cycles_shaders_test.py")
    # Cycles' render settings laid out as Blender's are (docs/done/RENDERER_HINTS.md §5), tools/cycles_renderer_hints.py.
    add_test(NAME usdcc_cycles_renderer_hints COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/cycles_renderer_hints_test.py")
    # The check of the comments' form (docs/COMMENTS.md §6), tools/comments.py.
    add_test(NAME usdcc_comment_check COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/comment_check_test.py")
    # What the configure downloads, when it works and when it doesn't (cmake/modules/UsdccDownload.cmake).
    add_test(NAME usdcc_download COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/download_test.py")
    if(WIN32)
        # ovrtx gets its own libraries where usdcc has others of the same name (docs/done/RTX_RENDER.md).
        set(_rtx_packages "")
        if(TARGET rtx_render_native)
            set(_rtx_packages --ovrtx "${USDCC_RTX_OVRTX_ROOT}" --ovstage "${USDCC_RTX_OVSTAGE_ROOT}")
        endif()
        add_test(NAME usdcc_rtx_library_names COMMAND "${USDCC_PYTHON_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/rtx_library_names_test.py" --usd "${USD_INSTALL}" --app "$<TARGET_FILE_DIR:usdcc>" ${_rtx_packages})
    endif()
endif()

# No Qt module that is GPL-3.0 only in the standard release (docs/RELEASE.md §6): the
# check tools/deploy.py runs on each deploy.
if(USDCC_PYTHON_EXECUTABLE)
    add_test(NAME usdcc_deploy_gpl_qt COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/deploy_gpl_qt_test.py")
    # A Linux deploy's libraries come from itself or the system, but for a graphics driver's.
    add_test(NAME usdcc_deploy_linux_libraries COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/deploy_linux_libraries_test.py")
    # What a macOS deploy asks otool, once per state of a file.
    add_test(NAME usdcc_macho_answers COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/macho_answers_test.py")
    if(APPLE OR WIN32)
        # The clones tools/build_deploy.py may switch to other branches, and when; and its deploy's profile.
        add_test(NAME usdcc_build_deploy COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/build_deploy_test.py")
    endif()
endif()

# Thumbnails drawn by Storm with OpenGL on a thread of its own (docs/in-progress/ASSET_BROWSER.md
# §4.2), which Qt's offscreen platform has none for: on the platform USDCC_SMOKE_RENDER names (xcb
# under Xvfb on Linux CI), else skipped. On Windows on its own platform, where a machine without a
# GPU says so and passes. On macOS Storm draws with Metal, offscreen too.
if(WIN32)
    add_test(NAME usdcc_thumbnail_render COMMAND usdcc_ui_tests thumbnail_)
elseif(NOT APPLE)
    add_test(NAME usdcc_thumbnail_render
        COMMAND sh -c "test -n \"$USDCC_SMOKE_RENDER\" || exit 77; QT_QPA_PLATFORM=$USDCC_SMOKE_RENDER exec \"$0\" thumbnail_"
                "$<TARGET_FILE:usdcc_ui_tests>")
endif()
if(NOT APPLE)
    get_test_property(usdcc_ui_tests_1 ENVIRONMENT_MODIFICATION _usdcc_thumbnail_render_environment)
    set_tests_properties(usdcc_thumbnail_render PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
    if(_usdcc_thumbnail_render_environment)
        set_tests_properties(usdcc_thumbnail_render PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_thumbnail_render_environment}")
    endif()
endif()

# The app itself, started and told to quit (docs/in-progress/STABILITY.md §4): what no test program
# runs is main(), with its start-up, the session it restores and its teardown. Each start is
# offscreen and in a test profile of its own. Needs PySide6, through which a script quits the
# app, and the environment the UI tests have (OpenUSD's libraries and plugins).
if(USDCC_PYTHON_EXECUTABLE AND TARGET usdcc_ui_python)
    add_test(NAME usdcc_app_smoke
        COMMAND "${USDCC_PYTHON_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/app_smoke_test.py"
                --app "$<TARGET_FILE:usdcc>" --data "${CMAKE_SOURCE_DIR}/test_data")
    get_test_property(usdcc_ui_tests_1 ENVIRONMENT_MODIFICATION _usdcc_app_smoke_environment)
    set_tests_properties(usdcc_app_smoke PROPERTIES TIMEOUT 900)
    if(_usdcc_app_smoke_environment)
        set_tests_properties(usdcc_app_smoke PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_app_smoke_environment}")
    endif()
endif()

# A debugger attached to the app (editor_debug_test.cpp): its own run, as debugpy stays
# loaded, and the exit code is part of it.
if(USDCC_BUILD_EDITOR_LINK AND USDCC_DEBUGPY_DIR)
    add_test(NAME usdcc_editor_debug COMMAND usdcc_python_tests editor_debug)
    get_test_property(usdcc_python_tests ENVIRONMENT_MODIFICATION _usdcc_editor_debug_environment)
    set_tests_properties(usdcc_editor_debug PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;USDCC_TEST_DEBUGGER=1"
        TIMEOUT 300)
    if(_usdcc_editor_debug_environment)
        set_tests_properties(usdcc_editor_debug PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_editor_debug_environment}")
    endif()
endif()

# Jolt's DLL beside every test program that links the physics backend, wherever Jolt was
# found (docs/done/PHYSICS.md).
foreach(_physics_test usdcc_tests usdcc_ui_tests usdcc_python_tests)
    if(TARGET ${_physics_test} AND USDCC_BUILD_PHYSICS_JOLT)
        add_custom_command(TARGET ${_physics_test} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Jolt::Jolt>" "$<TARGET_FILE_DIR:${_physics_test}>"
            VERBATIM)
    endif()
endforeach()

# usdcc_assets (docs/in-progress/REMOTE_ASSETS.md §14), in a test program of its own, without Qt:
# the fake:// protocol it resolves through has to be registered before anything asks
# OpenUSD for its resolver, which the other programs' tests do. The protocol is a
# plugin as a real one is: a resolver library and its plugInfo.json.
set(_usdcc_fake_protocol "${CMAKE_CURRENT_BINARY_DIR}/assets_fake_protocol")
add_library(usdccFakeProtocol SHARED assets_fake_protocol.cpp)
target_link_libraries(usdccFakeProtocol PRIVATE usdcc_assets)
# TF_REGISTRY_FUNCTION names the library it's in through these.
target_compile_definitions(usdccFakeProtocol PRIVATE MFB_PACKAGE_NAME=usdccFakeProtocol
                                                     MFB_ALT_PACKAGE_NAME=usdccFakeProtocol)
set_target_properties(
    usdccFakeProtocol
    PROPERTIES PREFIX ""
               RUNTIME_OUTPUT_DIRECTORY "$<1:${_usdcc_fake_protocol}>"
               LIBRARY_OUTPUT_DIRECTORY "$<1:${_usdcc_fake_protocol}>")
# file(GENERATE) evaluates $<TARGET_FILE_NAME>, the bracket argument notwithstanding.
file(GENERATE OUTPUT "${_usdcc_fake_protocol}/plugInfo.json" CONTENT [[{
    "Plugins": [{
        "Type": "library",
        "Name": "usdccFakeProtocol",
        "Root": ".",
        "LibraryPath": "$<TARGET_FILE_NAME:usdccFakeProtocol>",
        "ResourcePath": ".",
        "Info": { "Types": { "UsdccFakeResolver": {
            "bases": ["ArResolver"], "uriSchemes": ["fake"],
            "implementsContexts": true, "implementsScopedCaches": true,
            "usdccAssetsProtocol": true
        } } }
    }]
}
]])

# usdcc.assets' tests (assets_python_test.cpp) use it too.
target_compile_definitions(usdcc_python_tests PRIVATE USDCC_ASSETS_FAKE_PROTOCOL_DIR="${_usdcc_fake_protocol}")
add_dependencies(usdcc_python_tests usdccFakeProtocol)

add_executable(usdcc_assets_tests test_harness.h test_harness.cpp assets_test_main.cpp assets_test.cpp
                                  assets_net_test.cpp assets_test_server.h assets_test_server.cpp
                                  studio_config_test.cpp)
target_link_libraries(usdcc_assets_tests PRIVATE usdcc_assets usd sdf)
if(WIN32)
    # The test server's sockets.
    target_link_libraries(usdcc_assets_tests PRIVATE ws2_32)
endif()
# The http://, webdav://, s3:// and usdcc:// protocols, tested against a server inside the test program:
# those the build has (docs/in-progress/BUILD_OPTIONS.md); a protocol's tests need its directory
# defined.
target_compile_definitions(usdcc_assets_tests PRIVATE USDCC_ASSETS_FAKE_PROTOCOL_DIR="${_usdcc_fake_protocol}")
add_dependencies(usdcc_assets_tests usdccFakeProtocol)
if(USDCC_BUILD_HTTP)
    target_compile_definitions(usdcc_assets_tests PRIVATE USDCC_ASSETS_HTTP_PROTOCOL_DIR="${CMAKE_BINARY_DIR}/plugins/http/usd")
    add_dependencies(usdcc_assets_tests usdccHttpProtocol)
endif()
if(USDCC_BUILD_WEBDAV)
    target_compile_definitions(usdcc_assets_tests PRIVATE USDCC_ASSETS_WEBDAV_PROTOCOL_DIR="${CMAKE_BINARY_DIR}/plugins/webdav/usd")
    add_dependencies(usdcc_assets_tests usdccWebDavProtocol)
endif()
if(USDCC_BUILD_S3)
    target_compile_definitions(usdcc_assets_tests PRIVATE USDCC_ASSETS_S3_PROTOCOL_DIR="${CMAKE_BINARY_DIR}/plugins/s3/usd")
    add_dependencies(usdcc_assets_tests usdccS3Protocol)
endif()
if(USDCC_BUILD_ASSETSERVER)
    target_compile_definitions(usdcc_assets_tests
        PRIVATE USDCC_ASSETS_ASSETSERVER_PROTOCOL_DIR="${CMAKE_BINARY_DIR}/plugins/assetserver/usd")
    add_dependencies(usdcc_assets_tests usdccAssetServerProtocol)
endif()
foreach(_assets_target usdccFakeProtocol usdcc_assets_tests)
    # USD's headers ask for the release Python import library in every configuration.
    if(Python3_LIBRARY AND EXISTS "${Python3_LIBRARY}")
        target_link_libraries(${_assets_target} PRIVATE "${Python3_LIBRARY}")
    endif()
endforeach()
if(WIN32)
    # usdcc_assets.dll beside the test program, on every build, as
    # usdcc_deploy_core_library() does for the others. Not through it: that chains to
    # the other programs' copies, and so to the app's libraries, which this needs none of.
    add_custom_target(usdcc_assets_tests_copy_libraries
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:usdcc_assets_tests>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:usdcc_assets>" "$<TARGET_FILE_DIR:usdcc_assets_tests>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:CURL::libcurl>" "$<TARGET_FILE_DIR:usdcc_assets_tests>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:ZLIB::ZLIB>" "$<TARGET_FILE_DIR:usdcc_assets_tests>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:pugixml::shared>" "$<TARGET_FILE_DIR:usdcc_assets_tests>"
        VERBATIM)
    add_dependencies(usdcc_assets_tests_copy_libraries usdcc_assets)
    add_dependencies(usdcc_assets_tests usdcc_assets_tests_copy_libraries)
endif()
usdcc_deploy_python(usdcc_assets_tests)
add_test(NAME usdcc_assets_tests COMMAND usdcc_assets_tests)
if(WIN32)
    set_tests_properties(usdcc_assets_tests PROPERTIES ENVIRONMENT_MODIFICATION "${_usdcc_test_env}")
else()
    set_tests_properties(
        usdcc_assets_tests
        PROPERTIES
            ENVIRONMENT_MODIFICATION
            "${_usdcc_library_path}=path_list_prepend:${USD_INSTALL}/lib;PXR_PLUGINPATH_NAME=set:${USD_INSTALL}/plugin/usd")
endif()

# The S3 spike (docs/done/S3_RESOLVER.md §8): signed requests to a real S3, run by hand. Not
# a test. Beside usdcc_assets_tests, whose copied libraries it uses.
add_executable(usdcc_s3_spike s3_spike.cpp)
target_link_libraries(usdcc_s3_spike PRIVATE usdcc_assets pugixml::pugixml)
if(Python3_LIBRARY AND EXISTS "${Python3_LIBRARY}")
    target_link_libraries(usdcc_s3_spike PRIVATE "${Python3_LIBRARY}")
endif()
if(WIN32)
    add_dependencies(usdcc_s3_spike usdcc_assets_tests_copy_libraries)
endif()

# usdcc_peers (docs/done/PEERS.md §15), in a test program of its own: rooms over 127.0.0.1,
# with no USD and no widgets, as the library has none. libsodium's DLL is copied beside
# it by vcpkg's step, as a dependency of usdcc_peers.dll.
add_executable(usdcc_peers_tests test_harness.h test_harness.cpp test_main.cpp peers_test_support.h peers_test.cpp
                                 peers_rooms_test.cpp peers_discovery_test.cpp peers_transfer_test.cpp)
# libsodium too: the relay test speaks a page's side of the guest handshake itself, as the
# broadcast page does with libsodium.js (PEERS_PROTOCOL.md §3).
target_link_libraries(usdcc_peers_tests PRIVATE usdcc_peers Qt6::Network Qt6::Test unofficial-sodium::sodium)

# The Python package of PEERS.md §9 (src/usdcc_peers), tested against itself
# (usdcc_peers_python_tests) and against the C++ library (peers_python_test.cpp, in
# usdcc_peers_tests). Both need its two dependencies, websockets and PyNaCl, which go
# into a virtual environment of the build's own, build/peers-venv, made by the bundled
# uv from the pinned requirements.txt (network needed the first time).
set(_usdcc_peers_requirements "${CMAKE_SOURCE_DIR}/src/usdcc_peers/requirements.txt")
set(_usdcc_peers_venv "${CMAKE_BINARY_DIR}/peers-venv")
if(WIN32)
    set(_usdcc_peers_python "${_usdcc_peers_venv}/Scripts/python.exe")
else()
    set(_usdcc_peers_python "${_usdcc_peers_venv}/bin/python")
endif()
set(_usdcc_peers_uv "${USDCC_UV_EXE_PATH}")
if(NOT _usdcc_peers_uv)
    find_program(_usdcc_peers_uv uv)
endif()
if(_usdcc_peers_uv AND USDCC_PYTHON_EXECUTABLE)
    add_custom_command(
        OUTPUT "${_usdcc_peers_venv}/requirements.stamp"
        COMMAND "${_usdcc_peers_uv}" venv --quiet --allow-existing --python "${USDCC_PYTHON_EXECUTABLE}" "${_usdcc_peers_venv}"
        COMMAND "${_usdcc_peers_uv}" pip install --quiet --python "${_usdcc_peers_python}" -r "${_usdcc_peers_requirements}"
        COMMAND ${CMAKE_COMMAND} -E copy "${_usdcc_peers_requirements}" "${_usdcc_peers_venv}/requirements.stamp"
        DEPENDS "${_usdcc_peers_requirements}"
        COMMENT "Making build/peers-venv for usdcc_peers (websockets, PyNaCl)"
        VERBATIM)
    add_custom_target(usdcc_peers_python_env ALL DEPENDS "${_usdcc_peers_venv}/requirements.stamp")
    add_dependencies(usdcc_peers_tests usdcc_peers_python_env)
    target_sources(usdcc_peers_tests PRIVATE peers_python_test.cpp)
    target_compile_definitions(usdcc_peers_tests PRIVATE USDCC_PEERS_PYTHON="${_usdcc_peers_python}"
                                                         USDCC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    # usdcc_node queue --relay (node_test.cpp) hosts through the package's relay.
    add_dependencies(usdcc_tests usdcc_peers_python_env)
    target_compile_definitions(usdcc_tests PRIVATE USDCC_PEERS_PYTHON="${_usdcc_peers_python}"
                                                   USDCC_PEERS_PACKAGE_DIR="${CMAKE_SOURCE_DIR}/src/usdcc_peers")
    add_test(NAME usdcc_peers_python_tests
             COMMAND "${_usdcc_peers_python}" -m unittest discover -s "${CMAKE_CURRENT_SOURCE_DIR}/peers_python")
else()
    message(STATUS "No uv: usdcc_peers' Python tests are left out")
endif()

# The asset server (docs/in-progress/ASSET_SERVER.md, src/usdcc_assetserver), tested against an S3
# store in memory: its signing, its side of the store, its index, its API and its command. A virtual
# environment of its own, build/assetserver-venv, as usdcc_peers has, from its pinned
# requirements.txt; it needs Python 3.13, which OpenUSD's is. Against RustFS it's tested by
# .github/workflows/assetserver.yml.
set(_usdcc_assetserver_dir "${CMAKE_SOURCE_DIR}/src/usdcc_assetserver")
set(_usdcc_assetserver_venv "${CMAKE_BINARY_DIR}/assetserver-venv")
if(WIN32)
    set(_usdcc_assetserver_python "${_usdcc_assetserver_venv}/Scripts/python.exe")
else()
    set(_usdcc_assetserver_python "${_usdcc_assetserver_venv}/bin/python")
endif()
if(_usdcc_peers_uv AND USDCC_PYTHON_EXECUTABLE AND NOT USDCC_PYTHON_VERSION VERSION_LESS "3.13")
    add_custom_command(
        OUTPUT "${_usdcc_assetserver_venv}/requirements.stamp"
        COMMAND "${_usdcc_peers_uv}" venv --quiet --allow-existing --python "${USDCC_PYTHON_EXECUTABLE}" "${_usdcc_assetserver_venv}"
        COMMAND "${_usdcc_peers_uv}" pip install --quiet --python "${_usdcc_assetserver_python}" -r "${_usdcc_assetserver_dir}/requirements.txt"
        COMMAND ${CMAKE_COMMAND} -E copy "${_usdcc_assetserver_dir}/requirements.txt" "${_usdcc_assetserver_venv}/requirements.stamp"
        DEPENDS "${_usdcc_assetserver_dir}/requirements.txt"
        COMMENT "Making build/assetserver-venv for usdcc_assetserver (FastAPI, uvicorn, httpx)"
        VERBATIM)
    add_custom_target(usdcc_assetserver_python_env ALL DEPENDS "${_usdcc_assetserver_venv}/requirements.stamp")
    add_test(NAME usdcc_assetserver_python_tests
             COMMAND "${_usdcc_assetserver_python}" -m unittest discover -s "${_usdcc_assetserver_dir}/tests")
else()
    message(STATUS "No uv, or a Python before 3.13: usdcc_assetserver's tests are left out")
endif()
if(WIN32)
    # usdcc_peers.dll beside the test program on every build, as for usdcc_assets_tests.
    add_custom_target(usdcc_peers_tests_copy_libraries
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:usdcc_peers_tests>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:usdcc_peers>" "$<TARGET_FILE_DIR:usdcc_peers_tests>"
        VERBATIM)
    add_dependencies(usdcc_peers_tests_copy_libraries usdcc_peers)
    add_dependencies(usdcc_peers_tests usdcc_peers_tests_copy_libraries)
endif()
add_test(NAME usdcc_peers_tests COMMAND usdcc_peers_tests)
if(WIN32 AND _VCPKG_INSTALLED_DIR)
    # Debug links the release Qt, which isn't beside a Debug build's programs.
    set_tests_properties(usdcc_peers_tests PROPERTIES ENVIRONMENT_MODIFICATION
                         "PATH=path_list_prepend:${_VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
endif()

# usdcc_audio (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.1), in a test program of its own: no USD
# and no Qt, as the library has none, so that a sanitizer sees all of its code.
add_executable(usdcc_audio_tests test_harness.h test_harness.cpp audio_test_main.cpp audio_mix_test.cpp
                                 audio_peaks_test.cpp
                                 audio_decode_test.cpp audio_device_test.cpp audio_wav_test.cpp)
target_link_libraries(usdcc_audio_tests PRIVATE usdcc_audio)
target_compile_definitions(usdcc_audio_tests PRIVATE USDCC_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/test_data")
set_target_properties(usdcc_audio_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
add_test(NAME usdcc_audio_tests COMMAND usdcc_audio_tests)

# The harness's crash report (test_harness.cpp): a program that crashes on purpose.
# Its test passes when the report names the test, and the function it crashed in, which on
# Windows needs the PDB and DbgHelp's walk, elsewhere backtrace()'s symbols.
add_executable(usdcc_harness_crash_check test_harness.h test_harness.cpp harness_crash_check.cpp)
target_include_directories(usdcc_harness_crash_check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT MSVC)
    # Names in backtrace_symbols(), on Linux too.
    target_link_options(usdcc_harness_crash_check PRIVATE $<$<PLATFORM_ID:Linux>:-rdynamic>)
endif()
# Through a script, as CTest counts a crash as a failure whatever the output says.
add_test(NAME usdcc_harness_crash_check
         COMMAND "${CMAKE_COMMAND}" "-DPROGRAM=$<TARGET_FILE:usdcc_harness_crash_check>"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/harness_crash_check.cmake")

# The sanitizers' options, in every test program here (a sanitizer build only).
foreach(_usdcc_test_program usdcc_tests usdcc_ui_tests usdcc_python_tests usdcc_assets_tests usdcc_peers_tests
                            usdcc_audio_tests usdcc_harness_crash_check usdcc_log_exit_test)
    if(TARGET ${_usdcc_test_program})
        usdcc_sanitizer_options(${_usdcc_test_program})
    endif()
endforeach()

# What ctest -j runs at once. The shards of usdcc_ui_tests with anything. usdcc_tests,
# usdcc_schema_info, usdcc_viewport_schema and usdcc_pack_schema_*, the same program with the
# same settings folder, never together. The other tests one at a time: some share fixed
# temporary files, and some run single tests of a program that also runs whole.
get_property(_usdcc_all_tests DIRECTORY PROPERTY TESTS)
foreach(_usdcc_test ${_usdcc_all_tests})
    if(_usdcc_test IN_LIST _usdcc_ui_test_shards)
        continue()
    elseif(_usdcc_test STREQUAL "usdcc_tests" OR _usdcc_test STREQUAL "usdcc_schema_info"
           OR _usdcc_test STREQUAL "usdcc_viewport_schema" OR _usdcc_test MATCHES "^usdcc_pack_schema_")
        set_property(TEST ${_usdcc_test} APPEND PROPERTY RESOURCE_LOCK usdcc_tests_program)
    else()
        set_property(TEST ${_usdcc_test} APPEND PROPERTY RESOURCE_LOCK usdcc_one_at_a_time)
    endif()
endforeach()
