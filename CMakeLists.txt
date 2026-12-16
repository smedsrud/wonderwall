cmake_minimum_required(VERSION 3.21)

project(WonderWall VERSION 0.1.0 DESCRIPTION "Native fullscreen multi-window workspace" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

add_library(wonderwall_layout
    src/core/layout/layout_model.cpp
    src/core/layout/layout_model.h
)
target_link_libraries(wonderwall_layout PUBLIC Qt6::Core)
target_include_directories(wonderwall_layout PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(wonderwall
    src/main.cpp
    src/main_window.cpp
    src/main_window.h
)
target_link_libraries(wonderwall PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets wonderwall_layout)

if(MSVC)
    target_compile_options(wonderwall PRIVATE /W4 /permissive-)
    target_compile_options(wonderwall_layout PRIVATE /W4 /permissive-)
else()
    target_compile_options(wonderwall PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(wonderwall_layout PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(layout_model_tests tests/layout_model_tests.cpp)
    target_link_libraries(layout_model_tests PRIVATE wonderwall_layout Qt6::Core)
    add_test(NAME layout_model_tests COMMAND layout_model_tests)
endif()
