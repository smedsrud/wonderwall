cmake_minimum_required(VERSION 3.21)

project(WonderWall VERSION 0.1.0 DESCRIPTION "Native fullscreen multi-window workspace" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

add_executable(wonderwall
    src/main.cpp
    src/main_window.cpp
    src/main_window.h
)

target_link_libraries(wonderwall PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)

if(MSVC)
    target_compile_options(wonderwall PRIVATE /W4 /permissive-)
else()
    target_compile_options(wonderwall PRIVATE -Wall -Wextra -Wpedantic)
endif()
