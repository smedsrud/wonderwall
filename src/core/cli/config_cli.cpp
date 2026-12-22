#include "core/cli/config_cli.h"

#include "core/admin/admin_pin.h"
#include "core/admin/profile_edit.h"
#include "core/image/image.h"
#include "core/json/json.h"
#include "core/settings/settings.h"

#include <cstdio>
#include <iostream>
#include <algorithm>
#include <cstdlib>

namespace ww::cli {

namespace {

bool parseCell(const std::string &text, int *out)
{
    if (text.empty() || text.size() > 6)
        return false;
    int value = 0;
    for (char c : text) {
        if (c < '0' || c > '9')
            return false;
        value = value * 10 + (c - '0');
    }
    if (value <= 0)
        return false;
    *out = value;
    return true;
}

// "1,2,1" or "1 2 1" (several words): strict, locale independent (JSON).
bool parseSizes(const std::vector<std::string> &words, std::vector<double> *out)
{
    std::string text = "[";
    for (const auto &w : words) {
        for (char c : w) {
            if (!((c >= '0' && c <= '9') || c == '.' || c == ','))
                return false;
        }
        if (text.size() > 1 && text.back() != ',')
            text += ',';
        text += w;
    }
    text += "]";
    json::Value value;
    if (!json::parse(text, &value) || !value.isArray() || value.asArray().empty())
        return false;
    out->clear();
    for (const auto &item : value.asArray()) {
        if (!item.isNumber())
            return false;
        out->push_back(item.asNumber());
    }
    return true;
}

std::string appLabel(const AppSpec *app)
{
    if (!app)
        return "(no app)";
    std::string name = !app->name.empty() ? app->name : !app->appId.empty() ? app->appId : "custom";
    if (!app->appId.empty() && app->appId != name)
        name += " (" + app->appId + ")";
    else if (app->appId.empty() && !app->command.empty())
        name += ": " + app->command.front();
    return name;
}

std::string pad(std::string text, std::size_t width)
{
    if (text.size() < width)
        text.append(width - text.size(), ' ');
    return text;
}

std::string weights(const std::vector<double> &list)
{
    std::string out;
    for (double w : list)
        out += (out.empty() ? "" : " ") + json::formatNumber(w);
    return out;
}

// The layout as text: a map of cell IDs per grid position, then the cells.
std::string describe(const Profile &profile)
{
    const auto &layout = profile.layout;
    std::string out = "Grid: " + std::to_string(layout.rows()) + (layout.rows() == 1 ? " row" : " rows") +
                      " x " + std::to_string(layout.columns()) + (layout.columns() == 1 ? " column" : " columns") +
                      "  (row sizes " + weights(layout.rowWeights()) + ", column sizes " +
                      weights(layout.columnWeights()) + (layout.borders() ? ", borders on" : "") + ")\n" +
                      "Wall: " + adaptationLabel(layout.adaptation()) + "\n" +
                      "Text size: " + (profile.textSize > 0 ? std::to_string(profile.textSize) + " px" : std::string("from the screen")) +
                      "\n\n";
    std::size_t width = 1;
    for (const auto &c : layout.cells())
        width = std::max(width, std::to_string(c.id).size());
    for (int row = 0; row < layout.rows(); ++row) {
        out += "  ";
        for (int column = 0; column < layout.columns(); ++column) {
            std::string id = "?";
            for (const auto &c : layout.cells()) {
                if (row >= c.row && row < c.row + c.rowSpan && column >= c.column && column < c.column + c.columnSpan)
                    id = std::to_string(c.id);
            }
            out += std::string(width - id.size(), ' ') + id + (column + 1 < layout.columns() ? "  " : "");
        }
        out += "\n";
    }
    out += "\nCells:\n";
    std::vector<LayoutCell> cells = layout.cells();
    std::sort(cells.begin(), cells.end(), [](const LayoutCell &a, const LayoutCell &b) { return a.id < b.id; });
    for (const auto &c : cells) {
        std::string where = "row " + std::to_string(c.row + 1) + ", column " + std::to_string(c.column + 1);
        if (c.rowSpan > 1 || c.columnSpan > 1)
            where += ", " + std::to_string(c.rowSpan) + "x" + std::to_string(c.columnSpan);
        out += "  " + pad(std::to_string(c.id), width) + "  " + pad(where, 28) + appLabel(profile.appForCell(c.id)) +
               (c.scramble.empty() ? "" : "  (scrambled: " + c.scramble + ")") + "\n";
    }
    return out;
}

std::string catalog(const Settings &settings)
{
    if (settings.apps.empty())
        return "The catalog (settings.json) has no apps.\n";
    std::size_t width = 2;
    for (const auto &app : settings.apps)
        width = std::max(width, app.id.size());
    std::string out = "Apps in the catalog (use the ID with set-app):\n";
    for (const auto &app : settings.apps) {
        out += "  " + pad(app.id, width) + "  " + (app.name.empty() ? app.id : app.name);
        if (!app.command.empty())
            out += "  [" + app.command.front() + "]";
        out += "\n";
    }
    return out;
}

Result usageError(const std::string &message)
{
    Result r;
    r.exitCode = 2;
    r.err = message + "\n\n" + usage();
    return r;
}

Result failed(const std::string &message)
{
    Result r;
    r.exitCode = 1;
    r.err = message + "\n";
    return r;
}

} // namespace

std::string usage()
{
    return "usage: wonderwall --profile FILE.json [--settings FILE.json] config COMMAND\n"
           "\n"
           "  show                          the layout and the app in every cell\n"
           "  apps                          the apps in the catalog (settings.json)\n"
           "  set-app CELL APP|none         run catalog app APP in CELL, or no app\n"
           "  split CELL side-by-side|stacked\n"
           "                                split CELL in two (short: h or v)\n"
           "  merge CELL right|down|OTHER   merge CELL with its neighbour or cell OTHER\n"
           "  add-row CELL                  a row of new empty cells below CELL\n"
           "  add-column CELL               a column of new empty cells right of CELL\n"
           "  delete CELL                   delete CELL and its app; a neighbour takes its place\n"
           "  sizes rows|columns N,N,...    relative sizes, e.g. sizes columns 2,1\n"
           "  borders on|off                lines between the cells\n"
           "  wall brick|adaptive|shapeshifter\n"
           "                                how far the wall fits its grid to videos and applets\n"
           "  text-size PX|auto             the wall's text size (auto: from the screen's height)\n"
           "  scramble CELL LOOK|off        cover CELL, always: LOOK " + image::stoyLookList() + "\n"
           "  check                         check the profile as Save would\n"
           "  logo FILE.png|none            the picture in empty cells (copied to logo.png\n"
           "                                next to the profile), or no picture\n"
           "  pin                           a new PIN for Admin View (F10); it asks for the four digits\n"
           "  pin reset                     forget the PIN: the next F10 chooses a new one\n"
           "\n"
           "Changes are checked like Admin View's Save and written at once; a running\n"
           "WonderWall notices the new profile and restarts its apps with it.\n";
}

std::string programHelp(const std::string &platformOptions, const std::string &environment)
{
    return "WonderWall: real application windows in a grid of cells on one screen.\n"
           "\n"
           "Start (start.sh / start.cmd do this with the files next to them):\n"
           "  wonderwall --profile FILE.json [options]\n"
           "\n"
           "Options:\n"
           "  --profile FILE.json    the layout and the app in every cell (saved by Admin View)\n"
           "  --settings FILE.json   the app catalog Admin View offers (default: settings.json\n"
           "                         next to the profile)\n" +
           platformOptions +
           (image::kMaxStoyLook > 0
                ? "  --scrambled LOOK       start with the whole screen scrambled (0 static, 1 .. 3 the\n"
                  "                         pictures, 4 the text crawl; used when Save restarts WonderWall)\n"
                : "  --scrambled 0          start with the whole screen scrambled (TV static; used when\n"
                  "                         Save restarts WonderWall)\n") +
           "  --version              which build this is (also in Admin View and the log)\n"
           "  --help                 this text\n" +
           (environment.empty() ? std::string() : "Environment:\n" + environment) +
           "\n"
           "Control a running WonderWall (from any terminal, also over SSH):\n"
           "  wonderwall --profile FILE.json --send \"COMMAND\"\n"
           "    start N | stop N | restart N          the app in cell N\n"
           "    scramble on|off|toggle [LOOK]         the whole screen (LOOK: " + image::stoyLookList() + ")\n"
           "    quit                                  stop WonderWall and every app in its cells\n"
           "  wonderwall --profile FILE.json config COMMAND\n"
           "    change the layout, the apps, scrambled cells and the logo, like Admin View\n"
           "    (wonderwall --profile FILE.json config help)\n"
           "\n"
           "Keys:\n"
           "  F10      Admin View: layout, apps, Start / Stop, Save, Quit WonderWall.\n"
           "           While the screen is scrambled it first asks: Enter opens it, Esc keeps\n"
           "           the screen scrambled. Closing Admin View returns to the mode it came from.\n" +
           (image::kMaxStoyLook > 0
                ? "  F9       scramble the whole screen, F9 again to show it; while scrambled 0 .. 4\n"
                  "           pick the look (0 TV static, 1 .. 3 scramble-v1..3.png, 4 the text crawl)\n"
                : "  F9       scramble the whole screen with TV static, F9 again to show it\n"
                  "           (the lite build has no other looks)\n") +
           "\n"
           "Files next to the profile:\n"
           "  logo.png                    shown in cells without an app\n" +
           (image::kMaxStoyLook > 0 ? "  scramble-v1.png .. v3.png   scramble pictures; scramble-v4.txt the crawl text\n" : "") +
           "  admin.pin                   the PIN that opens Admin View, hashed\n"
           "  PROFILE.last-good           the last profile that worked (used if the profile breaks)\n"
           "Next to the settings (the app catalog):\n"
           "  apps/                       applets, run only once approved in Admin View\n"
           "\n"
           "Only one WonderWall runs at a time: a second start says so and exits with 3.\n"
           "Exit codes: 0 done, 1 failed, 2 wrong use, 3 already running.\n";
}

Result config(const std::vector<std::string> &args, FileSystem &fs, const std::string &profilePath,
              const std::string &settingsPath, std::istream *in)
{
    if (args.empty() || args[0] == "help" || args[0] == "--help" || args[0] == "-h") {
        Result r;
        r.out = usage();
        r.exitCode = args.empty() ? 2 : 0;
        return r;
    }
    const std::string &verb = args[0];
    if (verb == "logo") {
        if (args.size() != 2)
            return usageError("usage: logo FILE.png|none");
        const auto slash = profilePath.find_last_of("/\\");
        const std::string target =
            (slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1)) + "logo.png";
        Result r;
        std::string error;
        if (args[1] == "none") {
            if (!fs.remove(target, &error))
                return failed("Cannot remove " + target + ": " + error);
            r.out = "No logo: empty cells stay plain (" + target + " removed).\n";
            return r;
        }
        std::string data;
        if (!fs.read(args[1], &data, &error))
            return failed("Cannot read " + args[1] + ": " + error);
        image::Rgba picture;
        if (!image::decodePng(data, &picture, &error))
            return failed(args[1] + " is not a PNG WonderWall can show (" + error +
                          "). Export it as PNG first; SVG is not supported.");
        if (!fs.writeAtomic(target, data, &error))
            return failed("Cannot write " + target + ": " + error);
        r.out = "Logo: " + args[1] + " (" + std::to_string(picture.width) + "x" + std::to_string(picture.height) +
                ") copied to " + target + ". A running WonderWall shows it within a few seconds.\n";
        r.saved = true;
        return r;
    }
    if (verb == "pin") {
        if (args.size() > 2 || (args.size() == 2 && args[1] != "reset"))
            return usageError("usage: pin | pin reset   (the PIN is typed when asked for, not on the command line)");
        AdminPin pin(fs);
        pin.useProfile(profilePath);
        Result r;
        std::string error;
        if (args.size() == 2) {
            if (!fs.remove(AdminPin::pathFor(profilePath), &error))
                return failed("Cannot remove the PIN: " + error);
            r.out = "No PIN: the next one to press F10 chooses it.\n";
            return r;
        }
        std::string typed; // not an argument: those show in the list of processes and the shell's history
        if (!in)
            (void)std::fputs("The new PIN for Admin View (four digits), then Enter: ", stderr);
        std::getline(in ? *in : std::cin, typed);
        if (!typed.empty() && typed.back() == '\r')
            typed.pop_back();
        if (!pin.choose(typed, &error))
            return failed("The PIN was not changed: " + error + ".");
        r.out = "The PIN is saved. F10 asks for it from now on.\n";
        return r;
    }
    const LoadedSettings settings = loadSettings(fs, settingsPath);
    LoadedProfile loaded = loadProfile(fs, profilePath);
    std::string warning;
    if (loaded.source != ProfileSource::Profile) {
        warning = "Note: " + profilePath + " could not be used (" +
                  (loaded.problems.empty() ? std::string("missing") : loaded.problems.front()) + "); showing the " +
                  (loaded.source == ProfileSource::LastGood ? "last good profile" : "default profile") +
                  ", which is what WonderWall runs. A change replaces the broken file.\n";
    }
    if (!settings.problem.empty())
        warning += "Note: the catalog " + settingsPath + " is broken (" + settings.problem +
                   "); no app can be chosen until it is fixed.\n";
    Profile profile = loaded.profile;
    resolveApps(&profile, settings.settings);

    const auto withWarning = [&](Result r) {
        r.err = warning + r.err;
        return r;
    };

    if (verb == "show" || verb == "apps" || verb == "check") {
        if (args.size() != 1)
            return usageError("'" + verb + "' takes no arguments.");
        Result r;
        if (verb == "show") {
            r.out = "Profile: " + profilePath + "\n" + describe(profile);
        } else if (verb == "apps") {
            r.out = catalog(settings.settings);
        } else {
            Profile ignored;
            std::string error;
            if (loaded.source != ProfileSource::Profile)
                return withWarning(failed("The profile file cannot be used."));
            if (!edit::prepareSave(profile, settings.settings, &ignored, &error))
                return withWarning(failed("Not OK: " + error));
            for (const auto &app : profile.apps) {
                if (!app.problem.empty())
                    return withWarning(failed("Not OK: cell " + std::to_string(app.cell) + ": " + app.problem));
            }
            r.out = "OK: the profile is valid and every app is in the catalog.\n";
        }
        return withWarning(r);
    }

    // Edits: CELL comes first.
    int cell = 0;
    const bool noCell = verb == "sizes" || verb == "borders" || verb == "text-size" || verb == "wall";
    if (args.size() < 2 || (!noCell && !parseCell(args[1], &cell)))
        return usageError(verb == "sizes"     ? "usage: sizes rows|columns N,N,..."
                          : verb == "borders" ? "usage: borders on|off"
                          : verb == "wall"    ? "usage: wall brick|adaptive|shapeshifter"
                          : verb == "text-size" ? "usage: text-size PX|auto"
                                          : "'" + verb + "' needs a cell number first.");
    std::string error;
    std::string done;
    if (verb == "set-app") {
        if (args.size() != 3)
            return usageError("usage: set-app CELL APP|none");
        const std::string app = args[2] == "none" ? std::string() : args[2];
        if (!settings.problem.empty() && !app.empty())
            return withWarning(failed("The catalog is broken, so no app can be chosen."));
        if (!edit::setApp(&profile, settings.settings, cell, app, &error))
            return withWarning(failed(error + (app.empty() ? "" : " 'wonderwall config apps' lists them.")));
        done = app.empty() ? "Cell " + std::to_string(cell) + " has no app."
                           : "Cell " + std::to_string(cell) + " will run " + appLabel(profile.appForCell(cell)) + ".";
    } else if (verb == "split") {
        if (args.size() != 3)
            return usageError("usage: split CELL side-by-side|stacked");
        const std::string &how = args[2];
        Orientation orientation;
        if (how == "side-by-side" || how == "h" || how == "|")
            orientation = Orientation::Horizontal;
        else if (how == "stacked" || how == "v" || how == "-")
            orientation = Orientation::Vertical;
        else
            return usageError("split: say side-by-side (h) or stacked (v).");
        int added = 0;
        if (!edit::split(&profile, cell, orientation, &added, &error))
            return withWarning(failed(error));
        done = "Cell " + std::to_string(cell) + " split: new cell " + std::to_string(added) + ".";
    } else if (verb == "merge") {
        if (args.size() != 3)
            return usageError("usage: merge CELL right|down|OTHER");
        int other = 0;
        if (args[2] == "right" || args[2] == "down") {
            other = edit::neighbour(profile, cell, args[2] == "right", args[2] == "down");
            if (!other)
                return withWarning(failed("Cell " + std::to_string(cell) + " has no neighbour " + args[2] +
                                          " that shares its whole edge."));
        } else if (!parseCell(args[2], &other)) {
            return usageError("merge: say right, down or a cell number.");
        }
        int kept = 0;
        if (!edit::merge(&profile, cell, other, &kept, &error))
            return withWarning(failed(error));
        done = "Cells " + std::to_string(cell) + " and " + std::to_string(other) + " merged into cell " +
               std::to_string(kept) + ".";
    } else if (verb == "add-row" || verb == "add-column") {
        if (args.size() != 2)
            return usageError("usage: " + verb + " CELL");
        std::vector<int> added;
        const bool column = verb == "add-column";
        if (!(column ? edit::addColumn(&profile, cell, &added, &error) : edit::addRow(&profile, cell, &added, &error)))
            return withWarning(failed(error));
        std::string list;
        for (int id : added)
            list += (list.empty() ? "" : ", ") + std::to_string(id);
        done = std::string(column ? "Column added right of" : "Row added below") + " cell " + std::to_string(cell) +
               ": new " + (added.size() == 1 ? "cell " : "cells ") + list + ".";
    } else if (verb == "scramble") {
        if (args.size() != 3)
            return usageError("usage: scramble CELL " + image::stoyLookList() + " or off");
        const std::string look = args[2] == "on" ? "static" : args[2]; // on: TV static
        if (!profile.layout.setScramble(cell, look, &error))
            return withWarning(failed(error));
        done = "Cell " + std::to_string(cell) +
               (look == "off" ? std::string(" is not scrambled.")
                              : " is scrambled with " + look + ", until 'scramble " + std::to_string(cell) + " off'.");
    } else if (verb == "delete") {
        if (args.size() != 2)
            return usageError("usage: delete CELL");
        int grown = 0;
        if (!edit::removeCell(&profile, cell, &grown, &error))
            return withWarning(failed(error));
        done = "Cell " + std::to_string(cell) + " deleted; cell " + std::to_string(grown) + " took its place.";
    } else if (verb == "text-size") {
        char *end = nullptr;
        const long px = args.size() == 2 && args[1] != "auto" ? std::strtol(args[1].c_str(), &end, 10) : 0;
        if (args.size() != 2 || (args[1] != "auto" && (*end != '\0' || px < 8 || px > 400)))
            return usageError("usage: text-size PX|auto (PX: 8 to 400)");
        profile.textSize = static_cast<int>(px);
        done = px ? "The wall's text size: " + std::to_string(px) + " px (headings twice that, small text 0.7 times)."
                  : std::string("The wall's text size: from the screen's height.");
    } else if (verb == "wall") {
        Adaptation level{};
        if (args.size() != 2 || !parseAdaptation(args[1], &level))
            return usageError("usage: wall brick|adaptive|shapeshifter");
        profile.layout.setAdaptation(level);
        done = std::string("The wall: ") + adaptationLabel(level) + ".";
    } else if (verb == "borders") {
        if (args.size() != 2 || (args[1] != "on" && args[1] != "off"))
            return usageError("usage: borders on|off");
        profile.layout.setBorders(args[1] == "on");
        done = std::string("Borders between the cells: ") + args[1] + ".";
    } else if (verb == "sizes") {
        if (args.size() < 3 || (args[1] != "rows" && args[1] != "columns"))
            return usageError("usage: sizes rows|columns N,N,...");
        std::vector<double> sizes;
        if (!parseSizes({args.begin() + 2, args.end()}, &sizes))
            return usageError("sizes: give positive numbers, e.g. 2,1 or 1 1 2.");
        if (!edit::setSizes(&profile, args[1] == "rows", sizes, &error))
            return withWarning(failed(error));
        done = "New " + args[1] + " sizes: " + weights(args[1] == "rows" ? profile.layout.rowWeights()
                                                                         : profile.layout.columnWeights()) + ".";
    } else {
        return usageError("Unknown command '" + verb + "'.");
    }

    Profile toSave;
    if (!edit::prepareSave(profile, settings.settings, &toSave, &error))
        return withWarning(failed("Not saved: " + error));
    if (!saveProfile(fs, profilePath, toSave, &error))
        return withWarning(failed("Not saved: " + error));
    Result r;
    r.saved = true;
    r.out = done + " Saved " + profilePath + ".\n\n" + describe(profile);
    return withWarning(r);
}

} // namespace ww::cli
