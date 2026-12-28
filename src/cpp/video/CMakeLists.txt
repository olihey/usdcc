# usdcc.video: writing an .mp4 (docs/done/VIDEO.md). No USD, and of Qt its core alone.
#
# STATIC, for usdcc_usd_ui and the tests alone: nothing to deploy, and no part of the plugin SDK.

if(APPLE)
    # Objective-C++, which the C++ compiler takes too.
    set(_video_system_writer src/writer_mac.mm)
    set_source_files_properties(src/writer_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(WIN32)
    set(_video_system_writer src/writer_win.cpp)
else()
    set(_video_system_writer src/writer_none.cpp)
endif()

add_library(usdcc_video STATIC
    include/usdcc/video/writer.h
    src/nv12.cpp
    src/nv12.h
    src/writer.cpp
    src/writer_ffmpeg.cpp
    src/writers.h
    ${_video_system_writer}
)
target_include_directories(usdcc_video PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(usdcc_video PROPERTIES
    POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(usdcc_video PRIVATE Qt6::Core)
if(APPLE)
    target_link_libraries(usdcc_video PRIVATE
        "-framework Foundation" "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework CoreAudio")
elseif(WIN32)
    # Names of Media Foundation's, no DLL of it: writer_win.cpp loads those.
    target_link_libraries(usdcc_video PRIVATE mfuuid ole32)
endif()
