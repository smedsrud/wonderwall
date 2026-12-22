cmake_minimum_required(VERSION 3.21)

project(WonderWall VERSION 0.1.0 DESCRIPTION "Native fullscreen multi-window workspace" LANGUAGES CXX)

# Without a build type CMake compiles with no optimisation at all: several
# times slower. Visual Studio and Xcode choose it when building instead.
get_property(_ww_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _ww_multi_config AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Platform shell: x11 (Ubuntu window manager), win32 (Windows shell), macos
# (development platform) or none (core and tests only).
if(WIN32)
    set(_ww_default_platform win32)
elseif(APPLE)
    set(_ww_default_platform macos)
else()
    find_package(X11 QUIET)
    if(X11_FOUND)
        set(_ww_default_platform x11)
    else()
        set(_ww_default_platform none)
    endif()
endif()
set(WONDERWALL_PLATFORM ${_ww_default_platform} CACHE STRING "Platform shell: x11, win32, macos or none")
set_property(CACHE WONDERWALL_PLATFORM PROPERTY STRINGS x11 win32 macos none)
option(WONDERWALL_E2E "Register end-to-end tests (x11: needs Xvfb, xterm, xdotool)" OFF)
option(WONDERWALL_FUZZ "Build the profile fuzzer (requires Clang)" OFF)
option(WONDERWALL_LITE "TV static as the only scramble: no scramble pictures or crawl text, in the program or the package" OFF)

if(MSVC)
    # Static CRT everywhere: the .exe runs on a clean Windows with no
    # redistributables, and mixing /MT and /MD fails to link.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

# Hardening for everything built here: what a memory error in a parser
# (feeds, pictures, fonts, JSON) could otherwise be turned into. The fuzz
# build has its own instrumentation instead.
option(WONDERWALL_HARDEN "Compiler and linker hardening (stack protector, CFG, RELRO, PIE, checked standard library)" ON)
if(WONDERWALL_HARDEN AND NOT WONDERWALL_FUZZ)
    if(MSVC)
        # /sdl: more security checks and warnings as errors (C4146, C4700 ...).
        # _MSVC_STL_HARDENING: the standard library checks indexes and sizes
        # (operator[], front(), span ...) in release too (VS 2022 17.14+).
        add_compile_options(/GS /guard:cf /sdl)
        add_compile_definitions(_MSVC_STL_HARDENING=1)
        add_link_options(/guard:cf /DYNAMICBASE /NXCOMPAT)
        if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM|arm")
            add_link_options(/HIGHENTROPYVA /CETCOMPAT)
        endif()
    else()
        include(CheckPIESupported)
        check_pie_supported(LANGUAGES CXX)
        set(CMAKE_POSITION_INDEPENDENT_CODE ON)
        # Level 3 also checks buffers whose size is known only at run time;
        # older compilers have level 2 only (glibc warns about 3 there).
        set(ww_fortify 2)
        if(APPLE OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12)
           OR (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16))
            set(ww_fortify 3)
        endif()
        add_compile_options(-fstack-protector-strong
                            $<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE>
                            $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=${ww_fortify}>)
        # The standard library checks indexes and sizes (operator[], front(),
        # span ...) in every build, not only Debug: an out-of-range access
        # stops the program instead of reading or writing next to the data.
        if(APPLE)
            # libc++ 18 and newer have hardening modes; older ones (Xcode 15)
            # only assertions, and the newer ones refuse the old switch.
            include(CheckCXXSourceCompiles)
            check_cxx_source_compiles("#include <version>
#ifndef _LIBCPP_HARDENING_MODE_FAST
#error no hardening modes
#endif
int main() { return 0; }" WW_LIBCXX_HARDENING_MODES)
            if(WW_LIBCXX_HARDENING_MODES)
                add_compile_definitions($<IF:$<CONFIG:Debug>,_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE,_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST>)
            else()
                add_compile_definitions(_LIBCPP_ENABLE_ASSERTIONS=1)
            endif()
        else()
            add_compile_definitions(_GLIBCXX_ASSERTIONS)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_compile_options(-fstack-clash-protection)
            if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
                add_compile_options(-fcf-protection=full) # CET: shadow stack and indirect branch tracking
            elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
                add_compile_options(-mbranch-protection=standard) # the same on ARM: PAC and BTI
            endif()
            add_link_options(-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
        endif()
    endif()
endif()

# Format strings: a non-literal or unchecked one is caught at compile time,
# and a format with no arguments that is not a literal stops the build.
if(NOT MSVC)
    add_compile_options(-Wformat=2 -Werror=format-security)
endif()

# The core needs nothing but a C++20 compiler.
add_subdirectory(src/core)
if(WONDERWALL_FUZZ)
    # Instrument the core so the fuzzer gets coverage feedback from it.
    target_compile_options(wonderwall_core PRIVATE -fsanitize=fuzzer-no-link,address,undefined)
endif()

# Atomic file access for the current OS (POSIX or Win32), used by the shells.
add_library(wonderwall_fs STATIC src/platform/fs/native_file_system.cpp src/platform/fs/native_file_system.h)
target_link_libraries(wonderwall_fs PUBLIC wonderwall_core)
target_include_directories(wonderwall_fs PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(wonderwall_fs PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(wonderwall_fs PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()

include(CTest)

if(WONDERWALL_PLATFORM STREQUAL "x11")
    find_package(X11 REQUIRED)
    add_executable(wonderwall src/platform/x11/main.cpp)
    target_link_libraries(wonderwall PRIVATE X11::X11 wonderwall_core wonderwall_fs)
    # The C++ runtime is linked in, so the program runs on Ubuntu releases
    # with an older libstdc++ than the build machine; only libc and libX11
    # come from the system.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(wonderwall PRIVATE -static-libstdc++ -static-libgcc)
    endif()
    target_compile_options(wonderwall PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    # Runtime needs only libc and libX11 (+ its own libxcb/libXau/libXdmcp).
    target_link_options(wonderwall PRIVATE -static-libstdc++ -static-libgcc)
    if(BUILD_TESTING AND WONDERWALL_E2E)
        add_test(NAME e2e_x11
                 COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/x11_test.sh $<TARGET_FILE:wonderwall>)
        add_test(NAME e2e_x11_admin
                 COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/x11_admin.sh $<TARGET_FILE:wonderwall>)
        # Each test starts its own Xvfb on its own display number.
        set_tests_properties(e2e_x11 PROPERTIES ENVIRONMENT "DISPLAY_NUM=97")
        set_tests_properties(e2e_x11_admin PROPERTIES ENVIRONMENT "DISPLAY_NUM=95")
    endif()
elseif(WONDERWALL_PLATFORM STREQUAL "win32")
    add_executable(wonderwall src/platform/win32/main.cpp)
    add_executable(win32_probe tests/e2e/win32_probe.cpp) # e2e test helper
    foreach(target wonderwall win32_probe)
        target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN
                                                     _WIN32_WINNT=0x0A00)
        target_link_libraries(${target} PRIVATE user32 kernel32)
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        else()
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -municode)
            target_link_options(${target} PRIVATE -municode -static)
        endif()
    endforeach()
    target_link_libraries(wonderwall PRIVATE wonderwall_core wonderwall_fs winhttp advapi32)
elseif(WONDERWALL_PLATFORM STREQUAL "macos")
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    add_executable(wonderwall src/platform/macos/main.mm)
    set_target_properties(wonderwall PROPERTIES OBJCXX_STANDARD 20)
    # System frameworks only.
    target_link_libraries(wonderwall PRIVATE wonderwall_core wonderwall_fs
                          "-framework AppKit" "-framework ApplicationServices" "-framework Carbon"
                          "-framework WebKit")
    target_compile_options(wonderwall PRIVATE -fobjc-arc -Wall -Wextra)
elseif(NOT WONDERWALL_PLATFORM STREQUAL "none")
    message(FATAL_ERROR "Unknown WONDERWALL_PLATFORM '${WONDERWALL_PLATFORM}'")
endif()

# The delivery: one folder with the program and everything it reads (profile,
# app catalog, logo.png, scramble-v1..3.png, scramble-v4.txt, a start script). Copy it to a USB
# stick or the target machine as it is:
#   cmake --install build --prefix /Volumes/USB/WonderWall   (Windows: add --config Release)
# The files come from package/common (all platforms) and package/<platform>.
if(TARGET wonderwall)
    set(_package_dir "${WONDERWALL_PLATFORM}")
    if(WONDERWALL_PLATFORM STREQUAL "x11")
        set(_package_dir "linux")
    elseif(WONDERWALL_PLATFORM STREQUAL "win32")
        set(_package_dir "windows")
    endif()
    install(TARGETS wonderwall RUNTIME DESTINATION .)
    if(WONDERWALL_LITE) # only TV static: the pictures and the crawl text stay out
        install(DIRECTORY package/common/ DESTINATION . PATTERN "scramble-*" EXCLUDE PATTERN "README.txt" EXCLUDE)
    else()
        install(DIRECTORY package/common/ DESTINATION . PATTERN "README.txt" EXCLUDE)
    endif()
    # README.txt names the build under its title, so a folder on a disk can be
    # matched to its download without starting the program.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS package/common/README.txt)
    file(READ package/common/README.txt _readme)
    string(REGEX REPLACE "^(WonderWall\r?\n=+\r?\n)" "\\1\nBuild: ${WW_VERSION_TEXT}\n" _readme "${_readme}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/README.txt "${_readme}")
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/README.txt DESTINATION .)
    install(DIRECTORY package/${_package_dir}/ DESTINATION . USE_SOURCE_PERMISSIONS)
endif()

if(BUILD_TESTING AND WONDERWALL_LITE) # the full build's looks are not there: only what lite changes
    add_executable(lite_tests tests/lite_tests.cpp)
    target_link_libraries(lite_tests PRIVATE wonderwall_core)
    add_test(NAME lite_tests COMMAND lite_tests)
elseif(BUILD_TESTING)
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE wonderwall_core)
    target_compile_definitions(core_tests PRIVATE WW_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME core_tests COMMAND core_tests)
endif()
if(BUILD_TESTING)
    add_executable(fs_tests tests/fs_tests.cpp)
    target_link_libraries(fs_tests PRIVATE wonderwall_fs)
    add_test(NAME fs_tests COMMAND fs_tests)
endif()
if(BUILD_TESTING AND WONDERWALL_HARDEN AND NOT WONDERWALL_FUZZ)
    add_executable(hardening_test tests/hardening_test.cpp)
    add_test(NAME hardening_test
             COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:hardening_test> -P ${CMAKE_SOURCE_DIR}/tests/expect_stop.cmake)
endif()

if(WONDERWALL_FUZZ)
    add_executable(fuzz_profile tests/fuzz_profile.cpp)
    target_link_libraries(fuzz_profile PRIVATE wonderwall_core)
    target_compile_options(fuzz_profile PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_profile PRIVATE -fsanitize=fuzzer,address,undefined)
    add_executable(fuzz_truetype tests/fuzz_truetype.cpp)
    target_link_libraries(fuzz_truetype PRIVATE wonderwall_core)
    target_compile_options(fuzz_truetype PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_truetype PRIVATE -fsanitize=fuzzer,address,undefined)
    foreach(fuzzer fuzz_rss fuzz_png)
        add_executable(${fuzzer} tests/${fuzzer}.cpp)
        target_link_libraries(${fuzzer} PRIVATE wonderwall_core)
        target_compile_options(${fuzzer} PRIVATE -fsanitize=fuzzer,address,undefined)
        target_link_options(${fuzzer} PRIVATE -fsanitize=fuzzer,address,undefined)
    endforeach()
    add_executable(fuzz_admin tests/fuzz_admin.cpp)
    target_link_libraries(fuzz_admin PRIVATE wonderwall_core)
    target_compile_options(fuzz_admin PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(fuzz_admin PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
