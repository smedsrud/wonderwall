#pragma once

// settings.json: machine-wide settings, above all the app catalog — the
// allowlist of programs that Admin View may put in a cell.
//
// {
//   "version": 1,
//   "allowCustomCommands": false,
//   "allowCatalogEdit": false,
//   "adminPin": true,
//   "apps": [ { "id": "browser", "name": "Browser",
//               "command": ["firefox", "--kiosk", "--profile", "/var/lib/ww/ff1"] } ]
// }
//
// Profiles refer to catalog apps by id ({"cell": 1, "app": "browser"}). With
// allowCustomCommands false, a profile may not carry its own "command".
// allowCatalogEdit (default false) lets Admin View edit the catalog itself
// ("Edit sources": name, address and group; WonderWall makes the ID and the
// command, and programs only with allowCustomCommands); without it the
// catalog is a file-only allowlist. adminPin (default true): Admin View opens
// with a PIN (core/admin/admin_pin.h).
// Without a settings.json at all (development) everything is allowed, and
// there is no PIN.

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
    std::string sha256; // an applet (wonderwall:applet FOLDER): its folder's hash when it was approved
};

struct Settings
{
    bool allowCustomCommands = true;
    bool allowCatalogEdit = true;
    bool adminPin = true;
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
// Broken file: empty catalog, custom commands and catalog editing NOT
// allowed, so nothing unapproved can start because of a bad edit, and Admin
// View cannot overwrite the broken file.
LoadedSettings loadSettings(FileSystem &fs, const std::string &path);

// Validates, then writes `path` atomically.
bool saveSettings(FileSystem &fs, const std::string &path, const Settings &settings,
                  std::string *error = nullptr);

// A command as one line of text, for showing it: arguments separated by
// spaces; one with a space or a double quote, or an empty one, in double
// quotes, a double quote inside written twice.
std::string formatCommand(const std::vector<std::string> &command);

// What Admin View lets an operator edit of a catalog source: its name, its
// group and its address (a page, a feed, a program). The ID and the command
// are WonderWall's: the command is built from the address.
enum class SourceKind { Web, Feed, Program, Clock, Countdown, Incidents, Globe, Applet };
const char *sourceKindName(SourceKind kind) noexcept; // "Web page", "News feed", "Program", "Clock", ...
// False for the built-in apps that need nothing set (the clock, the sign).
bool sourceHasAddress(SourceKind kind) noexcept;
SourceKind sourceKind(const std::vector<std::string> &command);
// The page (--app=URL), the feed URLs (separated by spaces), the program
// (past wrappers such as env and dbus-run-session), the countdown's target
// time, the globe's options (separated by spaces), or empty for the clock.
std::string sourceAddress(const std::vector<std::string> &command);
// A new, unused catalog ID made from a name: "NRK Sport" -> "nrk-sport".
std::string newSourceId(const std::string &name, const Settings &settings);
// The command of source `id` with `address`, made from `base` (the command
// of source `baseId`): everything but the address is kept; a web page made
// from another source gets its own browser profile directory (baseId in the
// --user-data-dir= folder name becomes id). Without a base, a new source is
// made like the catalog's first source of its kind (a web page: its browser
// and flags), or from the address alone. Refuses an address that does not
// fit the kind (a page and a feed need http:// or https://).
// A browser command that opens `url` as an app, made like the catalog's
// first web page (its browser and flags), with its own profile directory for
// `id`. False if the catalog has no web page.
bool browserCommand(const Settings &settings, const std::string &id, const std::string &url,
                    std::vector<std::string> *out, std::string *error = nullptr);
bool sourceCommand(const Settings &settings, SourceKind kind, const std::string &id, const std::string &address,
                   const std::vector<std::string> *base, const std::string &baseId, std::vector<std::string> *out,
                   std::string *error = nullptr);

// Fills in the command of every app that refers to the catalog and enforces
// allowCustomCommands. Cells that cannot be resolved get AppSpec::problem
// set; they are shown as failed instead of starting. With `fs`, applets
// (wonderwall:applet FOLDER) become browser commands for their cell, if their
// folder in `appsFolder` is still the one approved (see core/applet/applet.h);
// without it they are left as they are (to check a profile, not to run it).
// An applet gets the wall's text sizes (the profile's textSize, or one made
// from `screenHeight`), and its app's aspectMin/aspectMax/minLines/textLevel
// are set from its app.json "size".
// "{data}" in a catalog command is the user's own folder for WonderWall's
// browser profiles: ~/.local/state/wonderwall (Linux, or $XDG_STATE_HOME),
// ~/Library/Application Support/WonderWall (macOS), %LOCALAPPDATA%\WonderWall
// (Windows). Unlike /tmp or C:\ProgramData, no other user can create or read
// a profile there. Empty if the platform does not say where home is.
std::string userDataFolder();
// `command` with every "{data}" replaced by `folder`.
std::vector<std::string> expandDataFolder(std::vector<std::string> command, const std::string &folder);

class FileSystem;
void resolveApps(Profile *profile, const Settings &settings, FileSystem *fs = nullptr,
                 const std::string &appsFolder = {}, int screenHeight = 1080);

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
