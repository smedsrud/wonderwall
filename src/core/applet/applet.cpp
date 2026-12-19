#include "core/applet/applet.h"

#include "core/json/json.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>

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

// The folder's hash: every file's path, size and bytes, in path order, so
// that a renamed, added, removed or changed file changes it.
bool folderHash(FileSystem &fs, const std::string &root, std::string *hex, std::string *error)
{
    std::vector<std::string> files;
    if (!collect(fs, root, "", 0, &files, error))
        return false;
    std::sort(files.begin(), files.end());
    std::string all;
    for (const auto &file : files) {
        std::string bytes;
        if (!fs.read(join(root, file), &bytes, error))
            return fail(error, file + ": " + (error ? *error : std::string()));
        if (all.size() + bytes.size() > kMaxBytes)
            return fail(error, "larger than " + std::to_string(kMaxBytes / (1024 * 1024)) + " MB");
        all += file;
        all.push_back('\0');
        all += std::to_string(bytes.size());
        all.push_back('\0');
        all += bytes;
    }
    *hex = sha256Hex(all);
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
            if (!value.isBool())
                return fail(error, "app.json: 'network' must be true or false");
            info->network = value.asBool();
        } else {
            return fail(error, "app.json: unknown field '" + key + "' (name, group, description, network)");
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
        std::snprintf(piece, sizeof piece, "%08x", static_cast<unsigned>(v));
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

AppletInfo readApplet(FileSystem &fs, const std::string &appsFolder, const std::string &folder)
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
    if (!folderHash(fs, root, &info.sha256, &error))
        info.problem = "apps/" + folder + ": " + error;
    return info;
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

bool appletCommand(const Settings &settings, FileSystem &fs, const std::string &appsFolder, const CatalogApp &entry,
                   int cell, std::vector<std::string> *out, std::string *error)
{
    if (entry.command.size() < 2 || entry.command.front() != kAppletCommand)
        return fail(error, "'" + entry.id + "' is not an applet");
    const AppletInfo applet = readApplet(fs, appsFolder, entry.command[1]);
    if (!applet.problem.empty())
        return fail(error, "applet '" + entry.id + "': " + applet.problem);
    if (entry.sha256.empty())
        return fail(error, "applet '" + entry.id + "' is not approved; approve it in Admin View (Edit sources)");
    if (applet.sha256 != entry.sha256)
        return fail(error, "applet '" + entry.id + "' (apps/" + applet.folder +
                               ") has changed since it was approved; approve it again in Admin View (Edit sources)");
    std::string query;
    for (std::size_t i = 2; i < entry.command.size(); ++i) { // key=value, from the catalog
        const std::string &word = entry.command[i];
        const std::size_t eq = word.find('=');
        query += (query.empty() ? "?" : "&") + percentEncode(word.substr(0, eq), false);
        if (eq != std::string::npos)
            query += "=" + percentEncode(word.substr(eq + 1), false);
    }
    query += (query.empty() ? "?" : "&") + std::string("cell=") + std::to_string(cell);
    const std::string url = fileUrl(join(join(appsFolder, applet.folder), "index.html")) + query;
    // Its own browser profile per cell: two cells can run the same applet.
    std::vector<std::string> command;
    if (!browserCommand(settings, "applet-" + entry.id + "-cell" + std::to_string(cell), url, &command, error))
        return fail(error, "applet '" + entry.id + "': " + (error ? *error : std::string()));
    if (!applet.network) { // nowhere to go: every address goes to a closed port
        command.push_back("--proxy-server=127.0.0.1:9");
        command.push_back("--proxy-bypass-list=<-loopback>");
        command.push_back("--host-resolver-rules=MAP * ~NOTFOUND");
    }
    command.push_back("--block-new-web-contents"); // no pop-up windows over the wall
    *out = std::move(command);
    return true;
}

} // namespace ww
