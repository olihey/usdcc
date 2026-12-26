# Viewport Broadcast (docs/done/VIEWPORT_BROADCAST.md): a bundled plugin, built and enabled in
# every build, that streams a viewport to web pages through a room of usdcc_peers.
#
#   usdcc_viewport_broadcast_core  the broadcast (Qt, usdcc_peers, and usdcc_core for its
#                                  worker), a static library the plugin and the tests share
#   usdcc_viewport_broadcast_ui    the Broadcast side panel (usdcc_ui), the same
#   viewport_broadcast             the plugin: the Broadcast entry, the viewport as its
#                                  picture, toasts; and the page, in web/
add_library(usdcc_viewport_broadcast_core STATIC src/broadcast.cpp src/broadcast.h src/video_encoder.cpp src/video_encoder.h)
target_include_directories(usdcc_viewport_broadcast_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(usdcc_viewport_broadcast_core PUBLIC usdcc_peers Qt6::Gui)
# core::runOnWorker() for the encoding, and its log. Already there through usdcc_ui wherever
# this is used (the panel, the plugin, usdcc_ui_tests); and SHARED, so still one LogHub.
target_link_libraries(usdcc_viewport_broadcast_core PRIVATE usdcc_core)
# H.264 (VIEWPORT_BROADCAST.md §11.9): the system's own encoder, nothing to ship.
if(APPLE)
    target_sources(usdcc_viewport_broadcast_core PRIVATE src/video_encoder_mac.cpp)
    target_link_libraries(usdcc_viewport_broadcast_core PUBLIC "-framework VideoToolbox" "-framework CoreMedia"
                                                               "-framework CoreVideo" "-framework CoreFoundation")
elseif(WIN32)
    target_sources(usdcc_viewport_broadcast_core PRIVATE src/video_encoder_win.cpp)
    target_link_libraries(usdcc_viewport_broadcast_core PUBLIC mfplat mfuuid ole32 oleaut32)
endif()
set_target_properties(usdcc_viewport_broadcast_core PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)

add_library(usdcc_viewport_broadcast_ui STATIC src/broadcast_panel.cpp src/broadcast_panel.h)
target_link_libraries(usdcc_viewport_broadcast_ui PUBLIC usdcc_viewport_broadcast_core usdcc_ui Qt6::Widgets)
set_target_properties(usdcc_viewport_broadcast_ui PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)

usdcc_add_plugin(viewport_broadcast
    ID org.usdcc.viewport-broadcast
    NAME "Viewport Broadcast"
    VERSION 0.1.0
    DESCRIPTION "Broadcast in a viewport's menu: a web link to watch that viewport live, with its watchers' chat and a Broadcast panel."
    SOURCES src/plugin.cpp)
target_link_libraries(viewport_broadcast PRIVATE usdcc_viewport_broadcast_ui)

# The page, which the room serves at / (PEERS_PROTOCOL.md §1).
set(_folder "${CMAKE_BINARY_DIR}/plugins/viewport_broadcast")
add_custom_command(TARGET viewport_broadcast POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/web" "${_folder}/web"
    # The app's theme as CSS, which every page usdcc serves shares
    # (docs/in-progress/RENDER_NODE.md §4.5).
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/src/cpp/ui/resources/theme/usdcc.css"
            "${_folder}/web/usdcc.css"
    # libsodium.js, for the page's encryption through a relay (VIEWPORT_BROADCAST.md §11.8),
    # and its licence in the plugin's folder, as Jolt's is in physics_jolt's.
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libsodium.js/sodium.js"
            "${_folder}/web/sodium.js"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libsodium.js/LICENSE"
            "${_folder}/licenses/libsodium.js/LICENSE"
    VERBATIM)
if(TARGET usdcc)
    # Where PluginManager::shippedFolder() looks, so a build loads it as a deployed app does.
    add_custom_target(viewport_broadcast_app_plugin
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${_folder}" "${USDCC_APP_INSTALL_ROOT}/plugins/viewport_broadcast"
        DEPENDS viewport_broadcast VERBATIM)
    add_dependencies(usdcc viewport_broadcast_app_plugin)
endif()
