#pragma once

// HTML applets: a folder under apps/ next to settings.json (the allowlist, so
// apps/ is as locked down as the catalog), with index.html and
// an optional app.json. An applet is not trusted because it is there: it runs
// only once it is in the catalog (settings.json), as
//
//   { "id": "globe", "name": "Globus", "command": ["wonderwall:applet", "globe"],
//     "sha256": "<the folder's hash when it was approved>" }
//
// and only while the folder still has that hash. WonderWall makes the browser
// command when a cell starts: the browser of the catalog's first web page,
// its own browser profile per cell, file:// to index.html, and no network
// unless app.json asks for it. Extra words after the folder are passed to the
// page as its query: ["wonderwall:applet", "globe", "zoom=2"] -> ?zoom=2&cell=3.
//
// app.json (all optional; anything else is refused, so a typo is noticed):
//   { "name": "Globus", "group": "Verktøy", "description": "...", "network": false,
//     "size": { "aspect": "16:9" or ["1:1", "2:1"], "minLines": 12, "text": "body" } }
// "size" is a wish, not an order: the wall fits the cell to it the way it
// fits a video, together with every other wish, as far as the grid allows.
//
// The page that runs is a copy: WonderWall reads the folder once, checks its
// hash, and writes the copy with the wall's stylesheet (ui::wallCss) linked
// first in index.html's <head>, so nothing can be swapped in after the check
// and the applet's own CSS still wins.

#include "core/settings/settings.h"
#include "core/storage/profile_store.h"
#include "core/ui/typography.h"

#include <string>
#include <vector>

namespace ww {

inline constexpr const char *kAppletCommand = "wonderwall:applet";

struct AppletInfo
{
    std::string folder;      // the folder's name under apps/, also the command's word
    std::string name;        // app.json, or the folder's name
    std::string group;       // app.json; may be empty
    std::string description; // app.json; may be empty
    bool network = false;    // app.json: may reach the network
    double aspectMin = 0, aspectMax = 0;           // app.json size.aspect (equal: one shape); 0: none
    int minLines = 0;                              // app.json size.minLines
    ui::TextLevel textLevel = ui::TextLevel::Body; // app.json size.text
    std::string sha256;      // the folder's hash now
    std::string problem;     // why it cannot run (no index.html, bad app.json, too large ...); empty: fine
};

// A folder name an applet may have: letters, digits, '-', '_', '.', not
// starting with '.', at most 64 characters.
bool isValidAppletFolder(const std::string &folder);

// The applets folder: apps/ next to settings.json (not the profile, which can
// be in the user's own folder, as with the Ubuntu session).
std::string appletsFolderFor(const std::string &settingsPath);

// Every folder under `appsFolder`, sorted by name; a missing apps/ is none.
std::vector<AppletInfo> findApplets(FileSystem &fs, const std::string &appsFolder);
// One applet (`problem` set if it is missing or broken).
AppletInfo readApplet(FileSystem &fs, const std::string &appsFolder, const std::string &folder);

// SHA-256 of a byte string, as 64 lowercase hex digits.
std::string sha256Hex(const std::string &bytes);

// "16:9" -> 1.777...; "2.39:1", "1.5" too. False for anything else.
bool parseAspect(const std::string &text, double *aspect);

// The browser command for a cell running catalog entry `entry`, an applet,
// with the wall's text sizes: the copy of the applet (see above) is written
// next to the cell's browser profile. Refuses an applet that is missing,
// broken, not approved or changed since. `info` (optional) gets what its
// app.json says.
bool appletCommand(const Settings &settings, FileSystem &fs, const std::string &appsFolder,
                   const CatalogApp &entry, int cell, const ui::Typography &typography,
                   std::vector<std::string> *out, std::string *error = nullptr, AppletInfo *info = nullptr);

// index.html with the wall's stylesheet linked first in its <head> (made if
// it has none). `href` is where the stylesheet is, relative to index.html.
std::string withWallCss(const std::string &html, const std::string &href);

// file:// URL for an absolute path (POSIX or Windows), percent-encoded.
std::string fileUrl(const std::string &absolutePath);

} // namespace ww
