#include "core/settings/settings.h"

#include "core/applet/applet.h"
#include "core/json/json.h"
#include "core/ui/clock.h"
#include "core/ui/globe.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>

#ifdef _WIN32
#include <cwchar>
#endif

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
        const bool applet = app.command.front() == kAppletCommand;
        if (applet && (app.command.size() < 2 || !isValidAppletFolder(app.command[1])))
            return fail(error, "Catalog applet '" + app.id + "' needs the name of its folder in apps/.");
        if (!app.sha256.empty() &&
            (!applet || app.sha256.size() != 64 ||
             app.sha256.find_first_not_of("0123456789abcdef") != std::string::npos))
            return fail(error, "Catalog app '" + app.id + "': 'sha256' is an applet's hash, 64 hex digits.");
    }
    return true;
}

std::string Settings::toJson() const
{
    json::Value root;
    root.set("version", json::Value::number(1));
    root.set("allowCustomCommands", json::Value::boolean(allowCustomCommands));
    root.set("allowCatalogEdit", json::Value::boolean(allowCatalogEdit));
    if (!adminPin) // the default (true) is not written
        root.set("adminPin", json::Value::boolean(false));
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
        if (!app.sha256.empty())
            item.set("sha256", json::Value::string(app.sha256));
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
            member.first != "allowCatalogEdit" && member.first != "adminPin" && member.first != "apps")
            return fail(error, "Unknown settings field '" + member.first + "'.");
    }
    Settings candidate;
    candidate.allowCatalogEdit = false; // only when the file says so
    if (const json::Value *allow = root.find("allowCustomCommands")) {
        if (!allow->isBool())
            return fail(error, "'allowCustomCommands' must be true or false.");
        candidate.allowCustomCommands = allow->asBool();
    }
    if (const json::Value *edit = root.find("allowCatalogEdit")) {
        if (!edit->isBool())
            return fail(error, "'allowCatalogEdit' must be true or false.");
        candidate.allowCatalogEdit = edit->asBool();
    }
    if (const json::Value *pin = root.find("adminPin")) {
        if (!pin->isBool())
            return fail(error, "'adminPin' must be true or false.");
        candidate.adminPin = pin->asBool();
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
            if (const json::Value *hash = item.find("sha256")) {
                if (!hash->isString())
                    return fail(error, "Catalog 'sha256' must be a string.");
                app.sha256 = hash->asString();
            }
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
            result.settings.allowCatalogEdit = false;
        } else {
            result.settings.adminPin = false; // no settings at all: development
        }
        return result;
    }
    result.found = true;
    if (!Settings::fromJson(text, &result.settings, &error)) {
        result.problem = path + ": " + error;
        result.settings = Settings();
        result.settings.allowCustomCommands = false; // fail closed
        result.settings.allowCatalogEdit = false;
    }
    return result;
}

bool saveSettings(FileSystem &fs, const std::string &path, const Settings &settings, std::string *error)
{
    if (!settings.validate(error))
        return false;
    return fs.writeAtomic(path, settings.toJson() + "\n", error);
}

std::string formatCommand(const std::vector<std::string> &command)
{
    std::string out;
    for (const auto &arg : command) {
        if (!out.empty())
            out.push_back(' ');
        const bool quote = arg.empty() || arg.find_first_of(" \t\"") != std::string::npos;
        if (!quote) {
            out += arg;
            continue;
        }
        out.push_back('"');
        for (const char c : arg) {
            if (c == '"')
                out.push_back('"');
            out.push_back(c);
        }
        out.push_back('"');
    }
    return out;
}

namespace {
std::string baseName(const std::string &path)
{
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return name;
}

// Where the program of a native command is: past "env VAR=value ...",
// "dbus-run-session ... --" and "conhost.exe".
std::size_t programIndex(const std::vector<std::string> &command)
{
    std::size_t i = 0;
    if (i < command.size() && baseName(command[i]) == "env") {
        ++i;
        while (i < command.size() && (command[i].find('=') != std::string::npos || command[i].rfind("-", 0) == 0))
            ++i;
    }
    if (i < command.size() && baseName(command[i]) == "dbus-run-session") {
        std::size_t j = i + 1;
        while (j < command.size() && command[j] != "--")
            ++j;
        i = j < command.size() ? j + 1 : i + 1;
    }
    if (i + 1 < command.size() && baseName(command[i]) == "conhost.exe")
        ++i;
    return std::min(i, command.empty() ? 0 : command.size() - 1);
}

bool webUrl(const std::string &url)
{
    return (url.rfind("https://", 0) == 0 && url.size() > 8) || (url.rfind("http://", 0) == 0 && url.size() > 7);
}

std::vector<std::string> words(const std::string &text)
{
    std::vector<std::string> out;
    std::string word;
    for (const char c : text + " ") {
        if (c == ' ' || c == '\t') {
            if (!word.empty())
                out.push_back(word);
            word.clear();
        } else {
            word.push_back(c);
        }
    }
    return out;
}
// A web page's command made from another one's (`base`, the command of source
// `from`): the address replaced, and, for another source, its own browser
// profile directory (from in the folder name becomes id); a template's own
// --wonderwall-* flags left out.
std::vector<std::string> webCommandFrom(const std::vector<std::string> &base, const std::string &from,
                                        const std::string &id, const std::string &url, bool templated)
{
    std::vector<std::string> command;
    for (const auto &arg : base) {
        if (arg.rfind("--app=", 0) == 0) {
            command.push_back("--app=" + url);
        } else if (arg.rfind("--wonderwall-", 0) == 0 && templated) {
            continue; // what that page needed, a new one may not
        } else if (arg.rfind("--user-data-dir=", 0) == 0 && from != id) {
            const std::string dir = arg.substr(16);
            const std::size_t cut = dir.find_last_of("/\\") + 1;
            std::string folder = dir.substr(cut);
            const std::size_t at = from.empty() ? std::string::npos : folder.find(from);
            folder = at != std::string::npos ? folder.replace(at, from.size(), id) : "wonderwall-" + id;
            command.push_back("--user-data-dir=" + dir.substr(0, cut) + folder);
        } else {
            command.push_back(arg);
        }
    }
    return command;
}
}

const char *sourceKindName(SourceKind kind) noexcept
{
    switch (kind) {
    case SourceKind::Web: return "Web page";
    case SourceKind::Feed: return "News feed";
    case SourceKind::Program: return "Program";
    case SourceKind::Clock: return "Clock";
    case SourceKind::Countdown: return "Countdown";
    case SourceKind::Incidents: return "Days without incidents";
    case SourceKind::Globe: return "Globe";
    case SourceKind::Applet: return "Applet";
    }
    return "?";
}

SourceKind sourceKind(const std::vector<std::string> &command)
{
    if (!command.empty() && command.front() == "wonderwall:clock")
        return SourceKind::Clock;
    if (!command.empty() && command.front() == "wonderwall:countdown")
        return SourceKind::Countdown;
    if (!command.empty() && command.front() == "wonderwall:incidents")
        return SourceKind::Incidents;
    if (ui::isGlobeCommand(command))
        return SourceKind::Globe;
    if (!command.empty() && command.front() == "wonderwall:rss")
        return SourceKind::Feed;
    if (!command.empty() && command.front() == kAppletCommand)
        return SourceKind::Applet;
    if (!browserAppUrl(command).empty())
        return SourceKind::Web;
    return SourceKind::Program;
}

std::string sourceAddress(const std::vector<std::string> &command)
{
    switch (sourceKind(command)) {
    case SourceKind::Web: return browserAppUrl(command);
    case SourceKind::Feed:
    case SourceKind::Globe:
    case SourceKind::Applet: { // the folder, then key=value for the page
        std::string urls;
        for (std::size_t i = 1; i < command.size(); ++i)
            urls += (urls.empty() ? "" : " ") + command[i];
        return urls;
    }
    case SourceKind::Program: return command.empty() ? std::string() : command[programIndex(command)];
    case SourceKind::Clock:
    case SourceKind::Incidents: break;
    case SourceKind::Countdown: return command.size() > 1 ? command[1] : std::string();
    }
    return {};
}

bool sourceHasAddress(SourceKind kind) noexcept
{
    return kind != SourceKind::Clock && kind != SourceKind::Incidents;
}

std::string newSourceId(const std::string &name, const Settings &settings)
{
    std::string id;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        std::string piece;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            piece = std::string(1, static_cast<char>(c));
        else if (c >= 'A' && c <= 'Z')
            piece = std::string(1, static_cast<char>(c - 'A' + 'a'));
        else if (c == 0xC3 && i + 1 < name.size()) { // æ ø å, Æ Ø Å, é ...
            const unsigned char d = static_cast<unsigned char>(name[++i]);
            piece = d == 0xA6 || d == 0x86 ? "ae" : d == 0xB8 || d == 0x98 ? "o" : d == 0xA5 || d == 0x85 ? "a"
                    : d == 0xA9 || d == 0x89 ? "e" : "-";
        } else {
            piece = "-";
            while (i + 1 < name.size() && (static_cast<unsigned char>(name[i + 1]) & 0xC0) == 0x80)
                ++i; // the rest of another character
        }
        if (piece == "-" && (id.empty() || id.back() == '-'))
            continue;
        id += piece;
    }
    while (!id.empty() && id.back() == '-')
        id.pop_back();
    if (id.size() > 56)
        id.resize(56);
    while (!id.empty() && id.back() == '-')
        id.pop_back();
    if (id.empty())
        id = "source";
    if (!settings.find(id))
        return id;
    for (int n = 2;; ++n)
        if (!settings.find(id + "-" + std::to_string(n)))
            return id + "-" + std::to_string(n);
}

bool browserCommand(const Settings &settings, const std::string &id, const std::string &url,
                    std::vector<std::string> *out, std::string *error)
{
    for (const auto &app : settings.apps)
        if (sourceKind(app.command) == SourceKind::Web) {
            *out = webCommandFrom(app.command, app.id, id, url, true);
            return true;
        }
    return fail(error, "there is no web page in the catalog to take the browser from; add one in settings.json first");
}

bool sourceCommand(const Settings &settings, SourceKind kind, const std::string &id, const std::string &address,
                   const std::vector<std::string> *base, const std::string &baseId, std::vector<std::string> *out,
                   std::string *error)
{
    std::string addr = address;
    addr.erase(0, addr.find_first_not_of(" \t"));
    addr.erase(addr.find_last_not_of(" \t") + 1);
    if (base && sourceKind(*base) != kind)
        base = nullptr; // another kind: made anew
    std::string from = baseId;
    bool templated = false;
    if (!base && kind == SourceKind::Web)
        for (const auto &app : settings.apps) // like the catalog's first web page
            if (sourceKind(app.command) == kind) {
                base = &app.command;
                from = app.id;
                templated = true;
                break;
            }
    switch (kind) {
    case SourceKind::Clock: // a clock with tenths stays one
        *out = base ? *base : std::vector<std::string>{"wonderwall:clock"};
        return true;
    case SourceKind::Countdown: {
        std::time_t target = 0;
        if (!ui::parseCountdownTarget(addr, std::time(nullptr), &target, error))
            return false;
        *out = {"wonderwall:countdown", addr};
        return true;
    }
    case SourceKind::Incidents:
        *out = {"wonderwall:incidents"};
        return true;
    case SourceKind::Applet: { // its folder in apps/, then key=value for the page
        const auto parts = words(addr);
        if (parts.empty())
            return fail(error, "Give the applet's folder in apps/.");
        if (!isValidAppletFolder(parts.front()))
            return fail(error, "'" + parts.front() + "' is not an applet folder name (letters, digits, - _ .).");
        // key=value words; a word without '=' goes on the value before it,
        // so a value can hold a space (name=France 24).
        *out = {kAppletCommand, parts.front()};
        for (std::size_t i = 1; i < parts.size(); ++i) {
            if (parts[i].front() == '=')
                return fail(error, "After the folder: options as key=value, not '" + parts[i] + "'.");
            if (parts[i].find('=') != std::string::npos)
                out->push_back(parts[i]);
            else if (out->size() > 2)
                out->back() += " " + parts[i];
            else
                return fail(error, "After the folder: options as key=value, not '" + parts[i] + "'.");
        }
        return true;
    }
    case SourceKind::Globe: {
        std::vector<std::string> command{"wonderwall:globe"};
        for (const auto &option : words(addr))
            command.push_back(option);
        std::string why;
        if (!ui::globeOptions(command, nullptr, &why))
            return fail(error, why);
        *out = std::move(command);
        return true;
    }
    case SourceKind::Feed: {
        const auto urls = words(addr);
        if (urls.empty())
            return fail(error, "Give the feed's address (https://...).");
        for (const auto &url : urls)
            if (!webUrl(url) && url.rfind("file://", 0) != 0)
                return fail(error, "'" + url + "' is not a feed address: it must start with https://, http:// or file://.");
        *out = {"wonderwall:rss"};
        out->insert(out->end(), urls.begin(), urls.end());
        return true;
    }
    case SourceKind::Program: {
        if (addr.empty())
            return fail(error, "Give the program (its path or name).");
        std::vector<std::string> command = base ? *base : std::vector<std::string>{addr};
        command[programIndex(command)] = addr;
        *out = std::move(command);
        return true;
    }
    case SourceKind::Web: {
        if (!webUrl(addr) || addr.find_first_of(" \t") != std::string::npos)
            return fail(error, "The address must be a web address that starts with https:// or http://.");
        if (!base)
            return fail(error, "There is no web page in the catalog to take the browser from; add one in settings.json first.");
        std::vector<std::string> command = webCommandFrom(*base, from, id, addr, templated);
        *out = std::move(command);
        return true;
    }
    }
    return fail(error, "Unknown kind of source.");
}

namespace {
constexpr const char *kDataToken = "{data}";

#ifdef _WIN32
std::string utf8FromWide(const wchar_t *wide)
{
    std::string out; // UTF-16 to UTF-8 by hand: the core has no Win32 headers
    for (const wchar_t *p = wide; *p; ++p) {
        std::uint32_t c = static_cast<std::uint16_t>(*p);
        if (c >= 0xD800 && c <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF) {
            c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<std::uint16_t>(p[1]) - 0xDC00);
            ++p;
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}
#endif
} // namespace

std::string userDataFolder()
{
#ifdef _WIN32
    // _wdupenv_s: a copy of its own, not a pointer into the environment.
    wchar_t *local = nullptr;
    std::size_t length = 0;
    std::string folder;
    if (_wdupenv_s(&local, &length, L"LOCALAPPDATA") == 0 && local && *local)
        folder = utf8FromWide(local) + "\\WonderWall";
    std::free(local);
    return folder;
#else
    const char *home = std::getenv("HOME");
#ifdef __APPLE__
    return home && *home == '/' ? std::string(home) + "/Library/Application Support/WonderWall" : std::string();
#else
    if (const char *state = std::getenv("XDG_STATE_HOME"); state && *state == '/')
        return std::string(state) + "/wonderwall";
    return home && *home == '/' ? std::string(home) + "/.local/state/wonderwall" : std::string();
#endif
#endif
}

std::vector<std::string> expandDataFolder(std::vector<std::string> command, const std::string &folder)
{
    const std::string token = kDataToken;
    for (auto &arg : command)
        for (std::size_t at = arg.find(token); at != std::string::npos; at = arg.find(token, at + folder.size()))
            arg.replace(at, token.size(), folder);
    return command;
}

void resolveApps(Profile *profile, const Settings &settings, FileSystem *fs, const std::string &appsFolder,
                 int screenHeight)
{
    const ui::Typography typography = ui::typographyFor(profile->textSize, screenHeight);
    const std::string dataFolder = userDataFolder();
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
            bool usesData = false;
            for (const auto &arg : entry->command)
                usesData = usesData || arg.find(kDataToken) != std::string::npos;
            if (usesData) {
                if (dataFolder.empty()) {
                    app.command.clear();
                    app.problem = "the catalog uses {data}, but this computer does not say where the user's home is";
                    continue;
                }
                if (fs) {
                    std::string why;
                    fs->makeFolders(dataFolder, &why);
                }
                app.command = expandDataFolder(app.command, dataFolder);
            }
            std::string why;
            AppletInfo applet;
            if (fs && sourceKind(entry->command) == SourceKind::Applet) {
                if (!appletCommand(settings, *fs, appsFolder, *entry, app.cell, typography, &app.command, &why, &applet)) {
                    app.command.clear();
                    app.problem = why;
                }
                app.aspectMin = applet.aspectMin;
                app.aspectMax = applet.aspectMax;
                app.minLines = applet.minLines;
                app.textLevel = static_cast<int>(applet.textLevel);
            }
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
