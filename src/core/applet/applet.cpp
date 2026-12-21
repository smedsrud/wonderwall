#include "core/applet/applet.h"

#include "core/json/json.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ww {

namespace {
constexpr int kMaxDepth = 8;
constexpr std::size_t kMaxFiles = 2000;
constexpr std::size_t kMaxBytes = 64 * 1024 * 1024;

bool fail(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
    return false;
}

// What file managers leave behind; not part of an applet.
bool ignored(const std::string &name)
{
    return name == ".DS_Store" || name == "Thumbs.db" || name == "desktop.ini";
}

std::string join(const std::string &folder, const std::string &name)
{
    if (folder.empty())
        return name;
    const char last = folder.back();
    return folder + (last == '/' || last == '\\' ? "" : "/") + name;
}

// Every file under `root`, as paths relative to it with '/', sorted.
bool collect(FileSystem &fs, const std::string &root, const std::string &relative, int depth,
             std::vector<std::string> *files, std::string *error)
{
    if (depth > kMaxDepth)
        return fail(error, "folders nested deeper than " + std::to_string(kMaxDepth));
    std::vector<FileSystem::Entry> entries;
    if (!fs.list(relative.empty() ? root : join(root, relative), &entries, error))
        return false;
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.name < b.name; });
    for (const auto &entry : entries) {
        if (ignored(entry.name))
            continue;
        const std::string path = relative.empty() ? entry.name : relative + "/" + entry.name;
        if (entry.folder) {
            if (!collect(fs, root, path, depth + 1, files, error))
                return false;
        } else {
            files->push_back(path);
            if (files->size() > kMaxFiles)
                return fail(error, "more than " + std::to_string(kMaxFiles) + " files");
        }
    }
    return true;
}

using Files = std::vector<std::pair<std::string, std::string>>; // relative path, bytes; sorted by path

// Every file of the applet, read once, so what is hashed is what is copied.
bool readFolder(FileSystem &fs, const std::string &root, Files *files, std::string *error)
{
    std::vector<std::string> paths;
    if (!collect(fs, root, "", 0, &paths, error))
        return false;
    std::sort(paths.begin(), paths.end());
    std::size_t total = 0;
    files->clear();
    for (const auto &path : paths) {
        std::string bytes;
        if (!fs.read(join(root, path), &bytes, error))
            return fail(error, path + ": " + (error ? *error : std::string()));
        total += bytes.size();
        if (total > kMaxBytes)
            return fail(error, "larger than " + std::to_string(kMaxBytes / (1024 * 1024)) + " MB");
        files->emplace_back(path, std::move(bytes));
    }
    return true;
}

// The folder's hash: every file's path, size and bytes, in path order, so
// that a renamed, added, removed or changed file changes it.
std::string hashFiles(const Files &files)
{
    std::string all;
    for (const auto &[path, bytes] : files) {
        all += path;
        all.push_back('\0');
        all += std::to_string(bytes.size());
        all.push_back('\0');
        all += bytes;
    }
    return sha256Hex(all);
}

constexpr const char *kReserved = "__wonderwall__"; // the copy's own folder (wall.css)

bool readSize(const json::Value &size, AppletInfo *info, std::string *error)
{
    if (!size.isObject())
        return fail(error, "app.json: 'size' must be an object (aspect, minLines, text)");
    for (const auto &[key, value] : size.asObject()) {
        if (key == "aspect") {
            std::vector<std::string> shapes;
            if (value.isString()) {
                shapes = {value.asString()};
            } else if (value.isArray() && value.asArray().size() == 2 && value.asArray()[0].isString() &&
                       value.asArray()[1].isString()) {
                shapes = {value.asArray()[0].asString(), value.asArray()[1].asString()};
            } else {
                return fail(error, "app.json: 'size.aspect' is a shape (\"16:9\") or a range ([\"1:1\", \"2:1\"])");
            }
            double a = 0, b = 0;
            if (!parseAspect(shapes.front(), &a) || !parseAspect(shapes.back(), &b))
                return fail(error, "app.json: 'size.aspect' must be shapes such as \"16:9\" or \"1:1\"");
            info->aspectMin = std::min(a, b);
            info->aspectMax = std::max(a, b);
        } else if (key == "minLines") {
            if (!value.isNumber() || value.asNumber() < 1 || value.asNumber() > 200 ||
                value.asNumber() != static_cast<int>(value.asNumber()))
                return fail(error, "app.json: 'size.minLines' must be a whole number, 1 to 200");
            info->minLines = static_cast<int>(value.asNumber());
        } else if (key == "text") {
            if (!value.isString() || !ui::parseTextLevel(value.asString(), &info->textLevel))
                return fail(error, "app.json: 'size.text' is display, body or small");
        } else {
            return fail(error, "app.json: unknown field 'size." + key + "' (aspect, minLines, text)");
        }
    }
    return true;
}

bool readManifest(const std::string &text, AppletInfo *info, std::string *error)
{
    json::Value root;
    if (!json::parse(text, &root, error))
        return fail(error, "app.json: " + (error ? *error : std::string()));
    if (!root.isObject())
        return fail(error, "app.json must be an object");
    for (const auto &member : root.asObject()) {
        const std::string &key = member.first;
        const json::Value &value = member.second;
        if (key == "name" || key == "group" || key == "description") {
            if (!value.isString() || value.asString().size() > (key == "description" ? 1000 : 200))
                return fail(error, "app.json: '" + key + "' must be a short text");
            (key == "name" ? info->name : key == "group" ? info->group : info->description) = value.asString();
        } else if (key == "network") {
            if (value.isBool())
                info->network = value.asBool();
            else if (value.isString() && value.asString() == "options")
                info->networkFromOptions = true;
            else
                return fail(error, "app.json: 'network' must be true, false or \"options\"");
        } else if (key == "size") {
            if (!readSize(value, info, error))
                return false;
        } else {
            return fail(error, "app.json: unknown field '" + key + "' (name, group, description, network, size)");
        }
    }
    return true;
}

std::string percentEncode(const std::string &text, bool keepSlash)
{
    static const char *const hex = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                           c == '-' || c == '_' || c == '.' || c == '~' || (keepSlash && (c == '/' || c == ':'));
        if (plain) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

// SHA-256 (FIPS 180-4).
constexpr std::array<std::uint32_t, 64> kRound = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
}

std::string sha256Hex(const std::string &bytes)
{
    std::array<std::uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::string data = bytes;
    const std::uint64_t bits = static_cast<std::uint64_t>(bytes.size()) * 8;
    data.push_back(static_cast<char>(0x80));
    while (data.size() % 64 != 56)
        data.push_back('\0');
    for (int i = 7; i >= 0; --i)
        data.push_back(static_cast<char>((bits >> (i * 8)) & 0xff));
    for (std::size_t chunk = 0; chunk < data.size(); chunk += 64) {
        std::array<std::uint32_t, 64> w{};
        for (int i = 0; i < 16; ++i)
            for (int b = 0; b < 4; ++b)
                w[static_cast<std::size_t>(i)] = (w[static_cast<std::size_t>(i)] << 8) |
                                                 static_cast<unsigned char>(data[chunk + static_cast<std::size_t>(i * 4 + b)]);
        for (std::size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t t1 = k + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRound[i] + w[i];
            const std::uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            k = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += k;
    }
    std::string out;
    char piece[9];
    for (const std::uint32_t v : h) {
        (void)std::snprintf(piece, sizeof piece, "%08x", static_cast<unsigned>(v));
        out += piece;
    }
    return out;
}

bool isValidAppletFolder(const std::string &folder)
{
    if (folder.empty() || folder.size() > 64 || folder.front() == '.')
        return false;
    return std::all_of(folder.begin(), folder.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
               c == '.';
    });
}

std::string appletsFolderFor(const std::string &settingsPath)
{
    const std::size_t cut = settingsPath.find_last_of("/\\");
    return cut == std::string::npos ? std::string("apps") : settingsPath.substr(0, cut + 1) + "apps";
}

namespace {
AppletInfo readAppletFiles(FileSystem &fs, const std::string &appsFolder, const std::string &folder, Files *files)
{
    AppletInfo info;
    info.folder = folder;
    info.name = folder;
    if (!isValidAppletFolder(folder)) {
        info.problem = "'" + folder + "' is not a name an applet folder can have (letters, digits, - _ .)";
        return info;
    }
    const std::string root = join(appsFolder, folder);
    std::string text, error;
    if (!fs.read(join(root, "index.html"), &text, &error)) {
        info.problem = "no index.html in apps/" + folder;
        return info;
    }
    if (fs.read(join(root, "app.json"), &text, &error) && !readManifest(text, &info, &error)) {
        info.problem = error;
        return info;
    }
    if (!readFolder(fs, root, files, &error)) {
        info.problem = "apps/" + folder + ": " + error;
        return info;
    }
    for (const auto &file : *files)
        if (file.first.rfind(std::string(kReserved) + "/", 0) == 0 || file.first == kReserved) {
            info.problem = "apps/" + folder + " has a folder " + kReserved + ", which is WonderWall's";
            return info;
        }
    info.sha256 = hashFiles(*files);
    return info;
}
}

AppletInfo readApplet(FileSystem &fs, const std::string &appsFolder, const std::string &folder)
{
    Files files;
    return readAppletFiles(fs, appsFolder, folder, &files);
}

std::vector<AppletInfo> findApplets(FileSystem &fs, const std::string &appsFolder)
{
    std::vector<AppletInfo> applets;
    std::vector<FileSystem::Entry> entries;
    std::string error;
    if (!fs.list(appsFolder, &entries, &error))
        return applets; // no apps/ folder: no applets
    std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) { return a.name < b.name; });
    for (const auto &entry : entries)
        if (entry.folder && entry.name.front() != '.')
            applets.push_back(readApplet(fs, appsFolder, entry.name));
    return applets;
}

std::string fileUrl(const std::string &absolutePath)
{
    std::string path = absolutePath;
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.size() >= 2 && path[1] == ':') // C:/...
        path = "/" + path;
    return "file://" + percentEncode(path, true);
}

bool parseAspect(const std::string &text, double *aspect)
{
    const std::size_t colon = text.find(':');
    char *end = nullptr;
    const double w = std::strtod(text.c_str(), &end);
    double h = 1;
    if (colon != std::string::npos) {
        if (end != text.c_str() + colon)
            return false;
        const char *rest = text.c_str() + colon + 1;
        h = std::strtod(rest, &end);
        if (end == rest)
            return false;
    }
    if (*end != '\0' || !(w > 0) || !(h > 0) || !(w / h > 0.2 && w / h < 5))
        return false;
    *aspect = w / h;
    return true;
}

bool isAllowedHostName(const std::string &host)
{
    std::string name = host;
    const bool wildcard = name.rfind("*.", 0) == 0;
    if (wildcard)
        name = name.substr(2);
    if (name.empty() || name.size() > 253)
        return false;
    std::vector<std::string> labels;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = name.find('.', start);
        labels.push_back(name.substr(start, dot == std::string::npos ? std::string::npos : dot - start));
        if (dot == std::string::npos)
            break;
        start = dot + 1;
    }
    if (labels.size() < 2)
        return false; // localhost, a single label: not a host on the network
    for (const auto &label : labels) {
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-')
            return false;
        for (const char c : label)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
                return false;
    }
    // The last label has a letter: no IP addresses (1.2.3.4).
    if (std::none_of(labels.back().begin(), labels.back().end(), [](char c) { return c >= 'a' && c <= 'z'; }))
        return false;
    return labels.back() != "localhost";
}

namespace {
std::string lowercase(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

}

std::string addressHost(const std::string &value)
{
    const std::string lower = lowercase(value);
    std::size_t start = 0;
    if (lower.rfind("https://", 0) == 0)
        start = 8;
    else if (lower.rfind("http://", 0) == 0)
        start = 7;
    else
        return {};
    std::string authority = lower.substr(start, lower.find_first_of("/?#", start) - start);
    if (authority.find('@') != std::string::npos)
        return {};
    const std::size_t colon = authority.find(':');
    if (colon != std::string::npos) {
        const std::string port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos)
            return {};
        authority = authority.substr(0, colon);
    }
    return authority;
}

bool hostAllowed(const std::string &host, const std::vector<std::string> &allowed)
{
    if (host.empty())
        return false;
    for (const auto &name : allowed) {
        if (name == host)
            return true;
        if (name.rfind("*.", 0) == 0) {
            const std::string under = name.substr(1); // ".example.com"
            if (host.size() > under.size() && host.compare(host.size() - under.size(), under.size(), under) == 0)
                return true;
        }
    }
    return false;
}

std::vector<std::string> appletHosts(const std::vector<std::string> &command)
{
    std::vector<std::string> hosts;
    for (std::size_t i = 2; i < command.size(); ++i) {
        const std::string &word = command[i];
        const std::size_t eq = word.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = word.substr(0, eq), value = word.substr(eq + 1);
        if (key == "hosts") {
            std::size_t start = 0;
            while (start <= value.size()) {
                const std::size_t comma = std::min(value.find(',', start), value.size());
                std::string name = lowercase(value.substr(start, comma - start));
                name.erase(0, name.find_first_not_of(' '));
                name.erase(name.find_last_not_of(' ') + 1);
                if (isAllowedHostName(name))
                    hosts.push_back(name);
                start = comma + 1;
            }
        } else if (const std::string host = addressHost(value); isAllowedHostName(host)) {
            hosts.push_back(host);
        }
    }
    std::sort(hosts.begin(), hosts.end());
    hosts.erase(std::unique(hosts.begin(), hosts.end()), hosts.end());
    return hosts;
}

BrowserNetwork browserNetwork(const std::vector<std::string> &command)
{
    BrowserNetwork network;
    network.closed = std::find(command.begin(), command.end(), "--proxy-server=127.0.0.1:9") != command.end();
    if (!network.closed)
        return network;
    const std::string flag = "--proxy-bypass-list=";
    for (const auto &arg : command) {
        if (arg.rfind(flag, 0) != 0)
            continue;
        std::size_t start = flag.size();
        while (start <= arg.size()) {
            const std::size_t semi = std::min(arg.find(';', start), arg.size());
            const std::string host = arg.substr(start, semi - start);
            if (isAllowedHostName(host))
                network.hosts.push_back(host);
            start = semi + 1;
        }
    }
    return network;
}

std::string webKitNetworkRules(const std::vector<std::string> &hosts)
{
    // WebKit's content rules know no disjunction (a|b): a rule per scheme.
    const auto rule = [](const std::string &filter, const char *action) {
        return "{\"trigger\":{\"url-filter\":\"" + filter + "\"},\"action\":{\"type\":\"" + action + "\"}}";
    };
    std::string rules = "[" + rule("^https?://", "block") + "," + rule("^wss?://", "block");
    for (const auto &host : hosts) {
        if (!isAllowedHostName(host))
            continue;
        const bool wildcard = host.rfind("*.", 0) == 0;
        std::string pattern = wildcard ? "[^/:@?#]+\\\\." : "";
        for (const char c : wildcard ? host.substr(2) : host) {
            if (c == '.')
                pattern += "\\\\.";
            else
                pattern.push_back(c);
        }
        // The host and nothing after it but a port: not "host.evil.example", not "host@evil.example".
        for (const char *scheme : {"^https?://", "^wss?://"})
            for (const char *end : {"/", ":[0-9]+/"})
                rules += "," + rule(scheme + pattern + end, "ignore-previous-rules");
    }
    return rules + "]";
}

std::string withWallCss(const std::string &html, const std::string &href)
{
    const std::string link = "<link rel=\"stylesheet\" href=\"" + href + "\">";
    std::string lower = html;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // First in <head>, so the applet's own styles come after it and win.
    for (const char *tag : {"<head", "<html"}) {
        std::size_t at = lower.find(tag);
        while (at != std::string::npos) {
            const char next = at + std::strlen(tag) < lower.size() ? lower[at + std::strlen(tag)] : '\0';
            if (next == '>' || next == ' ' || next == '\t' || next == '\n' || next == '\r') {
                const std::size_t close = lower.find('>', at);
                if (close == std::string::npos)
                    break;
                const bool head = std::string(tag) == "<head";
                return html.substr(0, close + 1) + (head ? link : "<head>" + link + "</head>") + html.substr(close + 1);
            }
            at = lower.find(tag, at + 1);
        }
    }
    return link + html;
}

bool appletCommand(const Settings &settings, FileSystem &fs, const std::string &appsFolder, const CatalogApp &entry,
                   int cell, const ui::Typography &typography, std::vector<std::string> *out, std::string *error,
                   AppletInfo *infoOut)
{
    if (entry.command.size() < 2 || entry.command.front() != kAppletCommand)
        return fail(error, "'" + entry.id + "' is not an applet");
    Files files;
    const AppletInfo applet = readAppletFiles(fs, appsFolder, entry.command[1], &files);
    if (infoOut)
        *infoOut = applet;
    if (!applet.problem.empty())
        return fail(error, "applet '" + entry.id + "': " + applet.problem);
    if (entry.sha256.empty())
        return fail(error, "applet '" + entry.id + "' is not approved; approve it in Admin View (Edit sources)");
    if (applet.sha256 != entry.sha256)
        return fail(error, "applet '" + entry.id + "' (apps/" + applet.folder +
                               ") has changed since it was approved; approve it again in Admin View (Edit sources)");
    // Its own browser profile per cell: two cells can run the same applet.
    std::vector<std::string> command;
    if (!browserCommand(settings, "applet-" + entry.id + "-cell" + std::to_string(cell), "about:blank", &command, error))
        return fail(error, "applet '" + entry.id + "': " + (error ? *error : std::string()));
    for (const auto &arg : command)
        if (arg.find("{data}") != std::string::npos) {
            const std::string data = userDataFolder();
            if (data.empty())
                return fail(error, "applet '" + entry.id + "': the catalog uses {data}, but this computer does not say where the user's home is");
            command = expandDataFolder(command, data);
            break;
        }
    std::string profileDir;
    for (const auto &arg : command)
        if (arg.rfind("--user-data-dir=", 0) == 0)
            profileDir = arg.substr(16);
    if (profileDir.empty())
        return fail(error, "applet '" + entry.id + "': the catalog's web page has no --user-data-dir to put the applet next to");

    // The copy that runs: what was hashed, with the wall's stylesheet. Its
    // folder is named by the hash and the text size, so it never holds an
    // older version's files.
    const std::string copy = join(join(profileDir, "WonderWall-applet"),
                                  applet.sha256.substr(0, 16) + "-t" + std::to_string(typography.body));
    for (const auto &[path, bytes] : files) {
        std::string content = bytes;
        if (path == "index.html")
            content = withWallCss(bytes, std::string(kReserved) + "/wall.css");
        const std::string target = join(copy, path);
        const std::size_t slash = target.find_last_of("/\\");
        if (!fs.makeFolders(target.substr(0, slash), error) || !fs.writeAtomic(target, content, error))
            return fail(error, "applet '" + entry.id + "': cannot write its copy: " + (error ? *error : std::string()));
    }
    if (!fs.makeFolders(join(copy, kReserved), error) ||
        !fs.writeAtomic(join(join(copy, kReserved), "wall.css"), ui::wallCss(typography), error))
        return fail(error, "applet '" + entry.id + "': cannot write its copy: " + (error ? *error : std::string()));

    std::string query;
    for (std::size_t i = 2; i < entry.command.size(); ++i) { // key=value, from the catalog
        const std::string &word = entry.command[i];
        const std::size_t eq = word.find('=');
        query += (query.empty() ? "?" : "&") + percentEncode(word.substr(0, eq), false);
        if (eq != std::string::npos)
            query += "=" + percentEncode(word.substr(eq + 1), false);
    }
    query += (query.empty() ? "?" : "&") + std::string("cell=") + std::to_string(cell) +
             "&textSize=" + std::to_string(typography.body) + "&source=" + percentEncode(entry.name, false);
    const std::string url = fileUrl(join(copy, "index.html")) + query;
    for (auto &arg : command)
        if (arg.rfind("--app=", 0) == 0)
            arg = "--app=" + url;
    if (!applet.network) {
        // Every address goes to a closed port and no name resolves, except
        // the hosts its options name ("network": "options"): they go straight.
        const std::vector<std::string> hosts =
            applet.networkFromOptions ? appletHosts(entry.command) : std::vector<std::string>();
        std::string bypass = "<-loopback>", resolve = "MAP * ~NOTFOUND";
        for (const auto &host : hosts) {
            bypass += ";" + host;
            resolve += ", EXCLUDE " + host;
        }
        command.push_back("--proxy-server=127.0.0.1:9");
        command.push_back("--proxy-bypass-list=" + bypass);
        command.push_back("--host-resolver-rules=" + resolve);
        // WebRTC can send UDP past the proxy, straight to an IP address.
        command.push_back("--force-webrtc-ip-handling-policy=disable_non_proxied_udp");
    }
    command.push_back("--block-new-web-contents"); // no pop-up windows over the wall
    *out = std::move(command);
    return true;
}

} // namespace ww
