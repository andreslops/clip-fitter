cmake_minimum_required(VERSION 3.20)
project(ClipFitter LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")      # static CRT: no redistributable needed
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)

add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
add_compile_options(/W3 /utf-8 /permissive- /EHsc)

# FFmpeg's libraries (shared build with headers and import libraries); see README.md.
set(FFMPEG_DIR "${CMAKE_SOURCE_DIR}/third_party/ffmpeg/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1"
    CACHE PATH "Folder of an FFmpeg shared build with include/, lib/ and bin/")
if(NOT EXISTS "${FFMPEG_DIR}/include/libavcodec/avcodec.h")
  message(FATAL_ERROR "FFmpeg libraries not found in ${FFMPEG_DIR}. Set -DFFMPEG_DIR=<folder>.")
endif()

option(SELFTEST "Build the self-test into the app (it keeps its windows off the main monitor)" OFF)

add_executable(ClipFitter WIN32
  src/app/main.cpp
  src/app/main_window.cpp
  src/app/main_window_selection.cpp
  src/app/main_window_audio.cpp
  src/app/main_window_crop.cpp
  src/app/main_window_output.cpp
  src/app/main_window_update.cpp
  src/app/player_window.cpp
  src/app/preview_view.cpp
  src/app/preview_files.cpp
  src/app/clipboard.cpp
  src/app/file_dialogs.cpp
  src/app/dialog.cpp
  src/app/quick_compress.cpp
  src/core/util.cpp
  src/core/process.cpp
  src/core/video_info.cpp
  src/core/crop.cpp
  src/core/encoder.cpp
  src/core/settings.cpp
  src/core/shell_menu.cpp
  src/core/json.cpp
  src/core/update.cpp
  src/media/gpu.cpp
  src/media/decoder.cpp
  src/media/converter.cpp
  src/media/preview_engine.cpp
  src/media/player_engine.cpp
  src/media/audio.cpp
  src/ui/gfx.cpp
  src/ui/window.cpp
  src/ui/widgets.cpp
  src/ui/text_field.cpp
  src/res/app.rc)
if(SELFTEST)
  target_sources(ClipFitter PRIVATE src/app/selftest.cpp)
  target_compile_definitions(ClipFitter PRIVATE SELFTEST)
endif()

target_include_directories(ClipFitter PRIVATE src "${FFMPEG_DIR}/include")
target_link_directories(ClipFitter PRIVATE "${FFMPEG_DIR}/lib")
target_link_libraries(ClipFitter PRIVATE
  avcodec avformat avutil swscale swresample
  user32 gdi32 shell32 ole32 oleaut32 uuid advapi32 shlwapi comctl32 comdlg32
  d3d11 dxgi d2d1 dwrite dcomp dwmapi shcore windowscodecs avrt winmm winhttp bcrypt delayimp)
# Only updating needs these: they are loaded when it does.
target_link_options(ClipFitter PRIVATE /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll)

# FFmpeg is loaded only when a video is first used, so it does not slow the window's opening.
file(GLOB FFMPEG_DLLS
  "${FFMPEG_DIR}/bin/avcodec-*.dll" "${FFMPEG_DIR}/bin/avformat-*.dll" "${FFMPEG_DIR}/bin/avutil-*.dll"
  "${FFMPEG_DIR}/bin/swscale-*.dll" "${FFMPEG_DIR}/bin/swresample-*.dll")
foreach(dll ${FFMPEG_DLLS})
  get_filename_component(name ${dll} NAME)
  target_link_options(ClipFitter PRIVATE "/DELAYLOAD:${name}")
endforeach()
add_custom_command(TARGET ClipFitter POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_DLLS} $<TARGET_FILE_DIR:ClipFitter>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFMPEG_DIR}/LICENSE.txt" $<TARGET_FILE_DIR:ClipFitter>/ffmpeg-libraries-LICENSE.txt
  VERBATIM)
set_source_files_properties(src/res/app.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_SOURCE_DIR}/src/res/app.manifest;${CMAKE_SOURCE_DIR}/src/res/icon.ico;${CMAKE_SOURCE_DIR}/src/res/version.h")
target_link_options(ClipFitter PRIVATE /MANIFEST:NO)     # the manifest comes from app.rc
