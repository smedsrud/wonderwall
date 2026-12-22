# WonderWall core: platform independent, C++20 standard library only.
# Linked by the platform shells (src/platform) and the tests.
# The version shown in Admin View and the log. On GitHub Actions it names
# the run, the branch (or PR) and the commit, so a download can be matched
# to its build.
set(WW_EDITION "")
if(WONDERWALL_LITE)
    set(WW_EDITION " lite")
endif()
if(DEFINED ENV{GITHUB_RUN_NUMBER})
    string(SUBSTRING "$ENV{GITHUB_SHA}" 0 7 WW_COMMIT)
    set(WW_VERSION_TEXT "${PROJECT_VERSION}${WW_EDITION} (build $ENV{GITHUB_RUN_NUMBER}, $ENV{GITHUB_REF_NAME}, ${WW_COMMIT})")
else()
    set(WW_VERSION_TEXT "${PROJECT_VERSION}${WW_EDITION} (local build)")
endif()
configure_file(version.cpp.in ${CMAKE_CURRENT_BINARY_DIR}/version.cpp @ONLY)
set(WW_VERSION_TEXT "${WW_VERSION_TEXT}" PARENT_SCOPE) # also written into the delivered README.txt

find_package(Threads REQUIRED) # the watchdog's thread
add_library(wonderwall_core STATIC
    ${CMAKE_CURRENT_BINARY_DIR}/version.cpp
    version.h
    applet/applet.cpp
    applet/applet.h
    admin/admin_pin.cpp
    admin/admin_pin.h
    admin/admin_view.cpp
    admin/admin_view.h
    admin/profile_edit.cpp
    admin/profile_edit.h
    cli/config_cli.cpp
    cli/config_cli.h
    image/image.cpp
    image/image.h
    log/changes.cpp
    log/changes.h
    log/log_file.cpp
    log/status.cpp
    log/status.h
    log/watchdog.cpp
    log/watchdog.h
    log/log_file.h
    feed/fetcher.h
    feed/hls.cpp
    feed/hls.h
    feed/rss.cpp
    feed/rss.h
    ui/builtin.cpp
    ui/builtin.h
    ui/clock.cpp
    ui/clock.h
    ui/display_list.h
    ui/video_places.cpp
    ui/video_places.h
    ui/incidents.cpp
    ui/incidents.h
    ui/globe.cpp
    ui/globe.h
    ui/globe_data.cpp
    ui/ticker.cpp
    ui/truetype.cpp
    ui/typography.cpp
    ui/typography.h
    ui/truetype.h
    ui/ticker.h
    json/json.cpp
    json/json.h
    layout/layout_model.cpp
    layout/fit.cpp
    layout/fit.h
    layout/layout_model.h
    profile/profile.cpp
    profile/profile.h
    process/command_line.cpp
    process/command_line.h
    supervisor/supervisor.cpp
    settings/settings.cpp
    settings/settings.h
    storage/profile_store.cpp
    storage/profile_store.h
    supervisor/supervisor.cpp
    supervisor/supervisor.h
)
if(WONDERWALL_LITE)
    target_compile_definitions(wonderwall_core PUBLIC WONDERWALL_LITE=1)
endif()
target_compile_features(wonderwall_core PUBLIC cxx_std_20)
target_include_directories(wonderwall_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
if(MSVC)
    target_compile_options(wonderwall_core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(wonderwall_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()

target_link_libraries(wonderwall_core PUBLIC Threads::Threads)
