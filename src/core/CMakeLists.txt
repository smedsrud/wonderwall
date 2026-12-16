# WonderWall core: platform independent, C++20 standard library only.
# Linked by the platform shells (src/platform) and the tests.
add_library(wonderwall_core STATIC
    admin/admin_view.cpp
    admin/admin_view.h
    admin/profile_edit.cpp
    admin/profile_edit.h
    cli/config_cli.cpp
    cli/config_cli.h
    image/image.cpp
    image/image.h
    log/log_file.cpp
    log/log_file.h
    feed/rss.cpp
    feed/rss.h
    ui/clock.cpp
    ui/clock.h
    ui/display_list.h
    ui/ticker.cpp
    ui/ticker.h
    json/json.cpp
    json/json.h
    layout/layout_model.cpp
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
target_compile_features(wonderwall_core PUBLIC cxx_std_20)
target_include_directories(wonderwall_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
if(MSVC)
    target_compile_options(wonderwall_core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(wonderwall_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()
