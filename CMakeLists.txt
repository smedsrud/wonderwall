cmake_minimum_required(VERSION 3.21)

project(WonderWall VERSION 0.1.0 DESCRIPTION "Native fullscreen multi-window workspace" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WONDERWALL_FUZZ "Build the profile fuzzer (requires Clang)" OFF)

# The core and its tests need nothing but a C++20 compiler.
add_subdirectory(src/core)
if(WONDERWALL_FUZZ)
    # Instrument the core so the fuzzer gets coverage feedback from it.
    target_compile_options(wonderwall_core PRIVATE -fsanitize=fuzzer-no-link,address,undefined)
endif()

# The original Qt shell is kept as an optional development POC only; the
# product direction is native platform shells without Qt (see docs).
option(WONDERWALL_QT_SHELL "Build the Qt 6 development shell" OFF)
if(WONDERWALL_QT_SHELL)
    set(CMAKE_AUTOMOC ON)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)
    add_executable(wonderwall src/main.cpp src/main_window.cpp src/main_window.h)
    target_link_libraries(wonderwall PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets wonderwall_core)
    if(MSVC)
        target_compile_options(wonderwall PRIVATE /W4 /permissive-)
    else()
        target_compile_options(wonderwall PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE wonderwall_core)
    add_test(NAME core_tests COMMAND core_tests)
endif()

# libFuzzer target for the profile parser (Clang only, development tool).
if(WONDERWALL_FUZZ)
    add_executable(fuzz_profile tests/fuzz_profile.cpp)
    target_link_libraries(fuzz_profile PRIVATE wonderwall_core)
    target_compile_options(fuzz_profile PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_profile PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
