#include "core/settings/settings.h"

#include "core/json/json.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace ww {

namespace {
bool fail(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
    return false;
}

bool readCommand(const json::Value *value, std::vector<std::string> *out, std::string *error,
                 const std::string &where)
{
    if (!value || !value->isArray())
        return fail(error, where + " has no 'command' list.");
    for (const auto &arg : value->asArray()) {
        if (!arg.isString())
            return fail(error, where + ": command items must be strings.");
        out->push_back(arg.asString());
    }
    return true;
}
}

bool isValidAppId(const std::string &id) noexcept
{
    if (id.empty() || id.size() > 64)
        return false;
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    });
}

const CatalogApp *Settings::find(const std::string &id) const noexcept
{
    for (const auto &app : apps) {
        if (app.id == id)
            return &app;
    }
    return nullptr;
}

std::vector<std::string> Settings::groups() const
{
    std::vector<std::string> out;
    bool ungrouped = false;
    for (const auto &app : apps) {
        if (app.group.empty())
            ungrouped = true;
        else if (std::find(out.begin(), out.end(), app.group) == out.end())
            out.push_back(app.group);
    }
    if (ungrouped)
        out.emplace_back();
    return out;
}

bool Settings::validate(std::string *error) const
{
    std::set<std::string> ids;
    if (apps.size() > 256)
        return fail(error, "Too many catalog apps.");
    for (const auto &app : apps) {
        if (!isValidAppId(app.id))
            return fail(error, "Catalog app id '" + app.id +
                                   "' must be 1-64 characters of a-z, 0-9, '-', '_' or '.'.");
        if (!ids.insert(app.id).second)
            return fail(error, "Catalog app '" + app.id + "' is defined more than once.");
        if (app.name.size() > 200)
            return fail(error, "Catalog app '" + app.id + "' has a name that is too long.");
        if (app.group.size() > 64)
            return fail(error, "Catalog app '" + app.id + "' has a group that is too long.");
        if (app.command.empty() || app.command.front().empty() || app.command.size() > 64)
            return fail(error, "Catalog app '" + app.id + "' needs a command of 1-64 arguments.");
    }
    return true;
}

std::string Settings::toJson() const
{
    json::Value root;
    root.set("version", json::Value::number(1));
    root.set("allowCustomCommands", json::Value::boolean(allowCustomCommands));
    json::Value list = json::Value::array();
    for (const auto &app : apps) {
        json::Value item;
        item.set("id", json::Value::string(app.id));
        if (!app.name.empty())
            item.set("name", json::Value::string(app.name));
        if (!app.group.empty())
            item.set("group", json::Value::string(app.group));
        json::Value command = json::Value::array();
        for (const auto &arg : app.command)
            command.push(json::Value::string(arg));
        item.set("command", command);
        list.push(item);
    }
    root.set("apps", list);
    return json::serialize(root);
}

bool Settings::fromJson(const std::string &text, Settings *out, std::string *error)
{
    json::Value root;
    if (!json::parse(text, &root, error))
        return false;
    int version = 0;
    if (!root.isObject() || !json::readInt(root.find("version"), &version) || version != 1)
        return fail(error, "Unsupported settings version.");
    for (const auto &member : root.asObject()) {
        if (member.first != "version" && member.first != "allowCustomCommands" &&
            member.first != "apps")
            return fail(error, "Unknown settings field '" + member.first + "'.");
    }
    Settings candidate;
    if (const json::Value *allow = root.find("allowCustomCommands")) {
        if (!allow->isBool())
            return fail(error, "'allowCustomCommands' must be true or false.");
        candidate.allowCustomCommands = allow->asBool();
    }
    if (const json::Value *apps = root.find("apps")) {
        if (!apps->isArray())
            return fail(error, "'apps' must be a list.");
        for (const auto &item : apps->asArray()) {
            if (!item.isObject())
                return fail(error, "Catalog entry is not an object.");
            CatalogApp app;
            const json::Value *id = item.find("id");
            if (!id || !id->isString())
                return fail(error, "Catalog entry has no 'id'.");
            app.id = id->asString();
            if (const json::Value *name = item.find("name")) {
                if (!name->isString())
                    return fail(error, "Catalog 'name' must be a string.");
                app.name = name->asString();
            }
            if (const json::Value *group = item.find("group")) {
                if (!group->isString())
                    return fail(error, "Catalog 'group' must be a string.");
                app.group = group->asString();
            }
            if (!readCommand(item.find("command"), &app.command, error, "Catalog app '" + app.id + "'"))
                return false;
            candidate.apps.push_back(std::move(app));
        }
    }
    if (!candidate.validate(error))
        return false;
    *out = std::move(candidate);
    return true;
}

LoadedSettings loadSettings(FileSystem &fs, const std::string &path)
{
    LoadedSettings result;
    std::string text, error;
    if (!fs.read(path, &text, &error)) {
        if (error != "file not found") {
            result.found = true;
            result.problem = path + ": " + error;
            result.settings.allowCustomCommands = false; // fail closed
        }
        return result;
    }
    result.found = true;
    if (!Settings::fromJson(text, &result.settings, &error)) {
        result.problem = path + ": " + error;
        result.settings = Settings();
        result.settings.allowCustomCommands = false; // fail closed
    }
    return result;
}

void resolveApps(Profile *profile, const Settings &settings)
{
    for (auto &app : profile->apps) {
        if (!app.appId.empty()) {
            const CatalogApp *entry = settings.find(app.appId);
            if (!entry) {
                app.command.clear();
                app.problem = "app '" + app.appId + "' is not in the catalog";
                continue;
            }
            app.command = entry->command;
            if (app.name.empty())
                app.name = entry->name;
        } else if (!settings.allowCustomCommands) {
            app.command.clear();
            app.problem = "custom commands are not allowed; choose an app from the catalog";
        }
    }
}

namespace {
std::string programFamily(const std::string &program)
{
    // macOS: ".../Google Chrome.app" or ".../Google Chrome.app/Contents/MacOS/Google Chrome"
    std::string path = program;
    if (const auto app = path.find(".app"); app != std::string::npos)
        path = path.substr(0, app);
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0)
        name.resize(name.size() - 4);
    if (name == "chrome" || name == "google-chrome" || name == "google-chrome-stable" ||
        name == "chromium" || name == "chromium-browser" || name == "google chrome")
        return "chromium";
    if (name == "msedge" || name == "microsoft-edge" || name == "microsoft-edge-stable" ||
        name == "microsoft edge")
        return "edge";
    if (name == "brave" || name == "brave-browser")
        return "brave";
    if (name == "firefox" || name == "firefox-esr")
        return "firefox";
    return {};
}

// The flag value that gives a browser instance its own profile, or empty.
std::string isolationKey(const std::string &family, const std::vector<std::string> &argv)
{
    for (std::size_t i = 1; i < argv.size(); ++i) {
        const std::string &arg = argv[i];
        if (family == "firefox") {
            if ((arg == "-profile" || arg == "--profile" || arg == "-P") && i + 1 < argv.size())
                return argv[i + 1];
        } else if (arg.rfind("--user-data-dir=", 0) == 0) {
            return arg.substr(16);
        }
    }
    return {};
}
}

std::string browserAppUrl(const std::vector<std::string> &command)
{
    if (command.empty())
        return {};
    const std::string family = programFamily(command.front());
    if (family != "chromium" && family != "edge" && family != "brave")
        return {};
    for (std::size_t i = 1; i < command.size(); ++i) {
        if (command[i].rfind("--app=", 0) == 0 && command[i].size() > 6)
            return command[i].substr(6);
    }
    return {};
}

bool wantsVideoFullscreen(const std::vector<std::string> &command)
{
    return !browserAppUrl(command).empty() &&
           std::find(command.begin() + 1, command.end(), "--wonderwall-video-fullscreen") != command.end();
}

std::vector<std::string> lintProfile(const Profile &profile)
{
    std::vector<std::string> warnings;
    std::map<std::string, std::vector<std::pair<int, std::string>>> byFamily;
    for (const auto &app : profile.apps) {
        if (app.command.empty())
            continue;
        const std::string family = programFamily(app.command.front());
        if (!family.empty())
            byFamily[family].push_back({app.cell, isolationKey(family, app.command)});
    }
    for (const auto &[family, uses] : byFamily) {
        if (uses.size() < 2)
            continue;
        std::map<std::string, std::vector<int>> byKey;
        for (const auto &[cell, key] : uses)
            byKey[key].push_back(cell);
        for (const auto &[key, cells] : byKey) {
            if (cells.size() < 2)
                continue; // one instance per profile directory is fine
            std::string list;
            for (int cell : cells)
                list += (list.empty() ? "" : ", ") + std::to_string(cell);
            if (key.empty()) {
                const char *flag = family == "firefox" ? "--profile DIR" : "--user-data-dir=DIR";
                warnings.push_back("cells " + list + " run " + family + " without a separate " + flag +
                                   "; the browser reuses one process, so its windows can open in "
                                   "the wrong cell");
            } else {
                warnings.push_back("cells " + list + " run " + family +
                                   " with the same profile directory '" + key +
                                   "'; give each cell its own");
            }
        }
    }
    return warnings;
}

} // namespace ww
