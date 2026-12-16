# WonderWall core: platform independent, C++20 standard library only.
# Used by the main build and by the platform spikes (add_subdirectory).
add_library(wonderwall_core STATIC
    json/json.cpp
    json/json.h
    layout/layout_model.cpp
    layout/layout_model.h
    profile/profile.cpp
    profile/profile.h
    process/command_line.cpp
    process/command_line.h
    supervisor/supervisor.cpp
    supervisor/supervisor.h
)
target_compile_features(wonderwall_core PUBLIC cxx_std_20)
target_include_directories(wonderwall_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
if(MSVC)
    target_compile_options(wonderwall_core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(wonderwall_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()
