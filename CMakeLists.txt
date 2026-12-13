cmake_minimum_required(VERSION 3.24)
project(WindowsInstantReplay VERSION 7.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    add_compile_definitions(
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A000000
    )
endif()

set(SOURCES
    src/main.cpp
)

if(WIN32)
    list(APPEND SOURCES resources/app.rc)
endif()

add_executable(WindowsInstantReplay WIN32 ${SOURCES})

target_include_directories(WindowsInstantReplay PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

# Optional/Recommended OS-Native Microsoft Edge WebView2 SDK (downloaded in CI or local third_party/webview2)
set(WEBVIEW2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2")
if(WIN32 AND EXISTS "${WEBVIEW2_ROOT}/build/native/include/WebView2.h")
    message(STATUS "Found Microsoft Edge WebView2 SDK at ${WEBVIEW2_ROOT}")
    target_include_directories(WindowsInstantReplay PRIVATE
        "${WEBVIEW2_ROOT}/build/native/include"
    )
    target_compile_definitions(WindowsInstantReplay PRIVATE WIR_HAS_WEBVIEW2=1)
    if(EXISTS "${WEBVIEW2_ROOT}/build/native/x64/WebView2LoaderStatic.lib")
        target_link_libraries(WindowsInstantReplay PRIVATE
            "${WEBVIEW2_ROOT}/build/native/x64/WebView2LoaderStatic.lib"
        )
        message(STATUS "Linking WebView2LoaderStatic.lib (single portable EXE, 0 extra DLLs)")
    elseif(EXISTS "${WEBVIEW2_ROOT}/build/native/x64/WebView2Loader.dll.lib")
        target_link_libraries(WindowsInstantReplay PRIVATE
            "${WEBVIEW2_ROOT}/build/native/x64/WebView2Loader.dll.lib"
        )
    endif()
else()
    message(STATUS "WebView2 SDK not found in third_party/webview2; building with fallback")
endif()

# Embedded In-Process FFmpeg libav* Shared SDK (zero external ffmpeg.exe / ffprobe.exe)
set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg")
if(WIN32 AND EXISTS "${FFMPEG_ROOT}/include/libavcodec/avcodec.h")
    message(STATUS "Found Embedded FFmpeg libav* SDK at ${FFMPEG_ROOT}")
    target_include_directories(WindowsInstantReplay PRIVATE "${FFMPEG_ROOT}/include")
    target_compile_definitions(WindowsInstantReplay PRIVATE WIR_HAS_LIBAV=1)
    target_link_libraries(WindowsInstantReplay PRIVATE
        "${FFMPEG_ROOT}/lib/avcodec.lib"
        "${FFMPEG_ROOT}/lib/avformat.lib"
        "${FFMPEG_ROOT}/lib/avutil.lib"
        "${FFMPEG_ROOT}/lib/swscale.lib"
        "${FFMPEG_ROOT}/lib/swresample.lib"
    )
else()
    message(STATUS "Embedded FFmpeg libav* SDK not found in third_party/ffmpeg")
endif()

if(MSVC)
    target_compile_options(WindowsInstantReplay PRIVATE /W3 /EHsc /utf-8 /bigobj /O2)
    target_link_options(WindowsInstantReplay PRIVATE /SUBSYSTEM:WINDOWS /MANIFEST:NO)
else()
    target_compile_options(WindowsInstantReplay PRIVATE -Wall -Wextra -Wno-unused-parameter -O2)
    if(WIN32)
        target_link_options(WindowsInstantReplay PRIVATE -mwindows -static -static-libgcc -static-libstdc++)
    endif()
endif()

if(WIN32)
    target_link_libraries(WindowsInstantReplay PRIVATE
        user32
        kernel32
        shell32
        advapi32
        psapi
        ole32
        oleaut32
        gdi32
        gdiplus
        comctl32
        comdlg32
        uxtheme
        msimg32
        dwmapi
        winhttp
        winmm
        avrt
        shlwapi
        uuid
        version
        d3d11
        dxgi
        wtsapi32
    )
endif()
