# Standalone build: this spike must not depend on Qt or anything but libX11.
cmake_minimum_required(VERSION 3.21)
project(WonderWallX11Spike LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(X11 REQUIRED)

add_executable(wonderwall-x11-spike wonderwall_x11_spike.cpp)
target_link_libraries(wonderwall-x11-spike PRIVATE X11::X11)
target_compile_options(wonderwall-x11-spike PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
# Runtime needs only libc and libX11 (+ its own libxcb/libXau/libXdmcp).
target_link_options(wonderwall-x11-spike PRIVATE -static-libstdc++ -static-libgcc)

enable_testing()
add_test(NAME x11_spike_xvfb
         COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/test_xvfb.sh $<TARGET_FILE:wonderwall-x11-spike>)
