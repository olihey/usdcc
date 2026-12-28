# usdcc.audio: a stage's sounds (docs/in-progress/AUDIO_IMPLEMENTATION.md): decoding files into
# memory, mixing them for any time, and playing the mix. No USD and no Qt.
#
# STATIC, for usdcc_usd_ui and the tests alone: nothing to deploy, and no part of the plugin SDK.

# miniaudio, one header (vcpkg.json). A build whose vcpkg_installed doesn't have it can say
# where it is: -DUSDCC_MINIAUDIO_INCLUDE_DIR=<folder with miniaudio.h>.
find_path(USDCC_MINIAUDIO_INCLUDE_DIR miniaudio.h REQUIRED)
find_package(Threads REQUIRED)

# Its code on its own, as ufbx is (src/plugins/fbx): its warnings are its own.
add_library(usdcc_miniaudio OBJECT src/miniaudio_impl.cpp)
target_compile_options(usdcc_miniaudio PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")
set_target_properties(usdcc_miniaudio PROPERTIES
    POSITION_INDEPENDENT_CODE ON USDCC_NO_WARNINGS ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)

if(APPLE)
    set(_audio_system_decoder src/decode_mac.cpp)
elseif(WIN32)
    set(_audio_system_decoder src/decode_win.cpp)
else()
    set(_audio_system_decoder src/decode_none.cpp)
endif()

add_library(usdcc_audio STATIC
    include/usdcc/audio/device.h
    include/usdcc/audio/mix.h
    include/usdcc/audio/peaks.h
    include/usdcc/audio/place.h
    include/usdcc/audio/sound.h
    include/usdcc/audio/wav.h
    src/decode.cpp
    src/device.cpp
    src/mix.cpp
    src/mp4.cpp
    src/mp4.h
    src/peaks.cpp
    src/place.cpp
    src/renderer.cpp
    src/renderer.h
    src/resample.cpp
    src/resample.h
    src/runs.h
    src/system_decoder.h
    src/wav.cpp
    ${_audio_system_decoder}
    $<TARGET_OBJECTS:usdcc_miniaudio>
)
target_include_directories(usdcc_audio PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(usdcc_audio PROPERTIES
    POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(usdcc_audio PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# The same for whoever includes the header: some of them change its structs.
foreach(_audio_target usdcc_miniaudio usdcc_audio)
    target_include_directories(${_audio_target} SYSTEM PRIVATE "${USDCC_MINIAUDIO_INCLUDE_DIR}")
    target_compile_definitions(${_audio_target} PRIVATE
        MA_NO_ENCODING MA_NO_GENERATION MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER)
    if(APPLE)
        # Linked, not loaded when it runs, which Apple's notarization may refuse.
        target_compile_definitions(${_audio_target} PRIVATE MA_NO_RUNTIME_LINKING)
    endif()
endforeach()
if(APPLE)
    target_link_libraries(usdcc_audio PRIVATE
        "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
elseif(WIN32)
    # Names of Media Foundation's, no DLL of it: decode_win.cpp loads those.
    target_link_libraries(usdcc_audio PRIVATE mfuuid ole32 shlwapi)
endif()
