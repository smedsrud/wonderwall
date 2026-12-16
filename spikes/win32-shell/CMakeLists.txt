# Standalone build: this spike must not depend on Qt or anything beyond Win32.
cmake_minimum_required(VERSION 3.21)
project(WonderWallWin32Spike LANGUAGES CXX)

# Static CRT for everything, core included: the .exe runs on a clean Windows
# with no redistributables, and mixing /MT and /MD fails to link (LNK2038).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../src/core ${CMAKE_CURRENT_BINARY_DIR}/core)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

foreach(target wonderwall-win32-spike ww-probe)
    if(target STREQUAL "wonderwall-win32-spike")
        add_executable(${target} wonderwall_win32_spike.cpp)
    else()
        add_executable(${target} ww_probe.cpp)
    endif()
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN
                                                 _WIN32_WINNT=0x0A00)
    target_link_libraries(${target} PRIVATE user32 kernel32)
    if(target STREQUAL "wonderwall-win32-spike")
        target_link_libraries(${target} PRIVATE wonderwall_core)
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -municode)
        target_link_options(${target} PRIVATE -municode -static)
    endif()
endforeach()
