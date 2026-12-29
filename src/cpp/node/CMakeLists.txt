# usdcc_node — usdcc on a machine with nobody at it (docs/in-progress/RENDER_NODE.md): one render
# from the command line, or a render node for peers' rooms. A console program beside usdcc.exe,
# with its DLLs, plugins and Python.
#
#   usdcc_node_core  what its commands decide, without a room or a window: the options, the
#                    render arguments and their overrides, the trust list, the key file, the
#                    queue's web page (the tests')
#   usdcc_node       the program
add_library(usdcc_node_core STATIC include/usdcc/node/node.h src/options.cpp src/render_options.cpp
                                   include/usdcc/node/render_options.h src/serve_support.cpp include/usdcc/node/serve_support.h
                                   src/queue_web.cpp include/usdcc/node/queue_web.h)
target_include_directories(usdcc_node_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(usdcc_node_core PUBLIC usdcc_render usdcc_peers Qt6::Core Qt6::Gui)
if(Python3_LIBRARY AND EXISTS "${Python3_LIBRARY}")
    target_link_libraries(usdcc_node_core PUBLIC "${Python3_LIBRARY}")
endif()

add_executable(usdcc_node src/main.cpp src/render_command.cpp src/serve_command.cpp src/queue_command.cpp
                          src/validate_command.cpp src/diff_command.cpp)
# usdcc_scripting comes with usdcc_scripting_app (named before it, it was linked twice).
target_link_libraries(usdcc_node PRIVATE usdcc_node_core usdcc_app_core usdcc_scripting_app Qt6::Widgets)
usdcc_sanitizer_options(usdcc_node)
# Beside usdcc.exe, so it finds the same DLLs, Qt plugins, OpenUSD plugins and Python.
set_target_properties(usdcc_node PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:usdcc>")
add_dependencies(usdcc_node usdcc)
if(WIN32)
    # Visual Studio's debugger, as for the app (src/cpp/app/CMakeLists.txt).
    set_target_properties(
        usdcc_node
        PROPERTIES
            VS_DEBUGGER_ENVIRONMENT
            "PATH=${USD_INSTALL}/bin;${USD_INSTALL}/lib;%PATH%\nPXR_PLUGINPATH_NAME=${USD_INSTALL}/plugin/usd")
endif()

# The queue's web page (docs/in-progress/RENDER_NODE.md §4.5), beside the program: web/ and the
# app's theme as CSS, which the page shares with the broadcast's.
add_custom_command(TARGET usdcc_node POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${USDCC_APP_PROGRAM_DATA_DIR}/node-web"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/web" "${USDCC_APP_PROGRAM_DATA_DIR}/node-web"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/src/cpp/ui/resources/theme/usdcc.css"
            "${USDCC_APP_PROGRAM_DATA_DIR}/node-web/usdcc.css"
    VERBATIM)
