cmake_minimum_required(VERSION 3.24)
project(WindowsInstantReplay VERSION 5.0.0 LANGUAGES CXX)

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
        uxtheme
        msimg32
        dwmapi
        winhttp
        winmm
        avrt
        shlwapi
        uuid
    )
endif()
