#pragma once

// settings.json: machine-wide settings, above all the app catalog — the
// allowlist of programs that Admin View may put in a cell.
//
// {
//   "version": 1,
//   "allowCustomCommands": false,
//   "apps": [ { "id": "browser", "name": "Browser",
//               "command": ["firefox", "--kiosk", "--profile", "/var/lib/ww/ff1"] } ]
// }
//
// Profiles refer to catalog apps by id ({"cell": 1, "app": "browser"}). With
// allowCustomCommands false, a profile may not carry its own "command".

#include "core/profile/profile.h"
#include "core/storage/profile_store.h"

#include <string>
#include <utility>
#include <vector>

namespace ww {

struct CatalogApp
{
    std::string id;
    std::string name;
    std::vector<std::string> command;
    std::string group; // a heading in Admin View's app list, e.g. "TV"; may be empty
};

struct Settings
{
    bool allowCustomCommands = true;
    std::vector<CatalogApp> apps;

    const CatalogApp *find(const std::string &id) const noexcept;
    // The groups in catalog order, each once; apps without a group come last,
    // under "".
    std::vector<std::string> groups() const;
    bool validate(std::string *error = nullptr) const;
    std::string toJson() const;
    static bool fromJson(const std::string &text, Settings *out, std::string *error = nullptr);
};

struct LoadedSettings
{
    Settings settings;
    bool found = false;   // false: no settings file, development defaults
    std::string problem;  // non-empty: file exists but is broken (fail closed)
};

// Missing file: empty catalog, custom commands allowed (development).
// Broken file: empty catalog and custom commands NOT allowed, so nothing
// unapproved can start because of a bad edit.
LoadedSettings loadSettings(FileSystem &fs, const std::string &path);

// Fills in the command of every app that refers to the catalog and enforces
// allowCustomCommands. Cells that cannot be resolved get AppSpec::problem
// set; they are shown as failed instead of starting.
void resolveApps(Profile *profile, const Settings &settings);

// Advice, not errors: e.g. two cells running the same browser without a
// separate profile directory, so the second window would open in the first
// browser process (and in the first cell).
std::vector<std::string> lintProfile(const Profile &profile);
// The page a browser command opens as an app window ("--app=URL" for the
// Chromium family: Chrome, Chromium, Edge, Brave), or empty for anything
// else. The macOS shell shows such cells itself, without a frame.
std::string browserAppUrl(const std::vector<std::string> &command);
// "--wonderwall-video-fullscreen" in a web cell's command: once the page has
// a video, it fills the cell (the play button of a live page is pressed
// first). Leaving fullscreen keeps it out until the page loads again. Only
// the macOS shell acts on it; Chrome ignores the flag.
bool wantsVideoFullscreen(const std::vector<std::string> &command);

bool isValidAppId(const std::string &id) noexcept;

} // namespace ww
