#include "core/feed/hls.h"

#include "core/applet/applet.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace ww::hls {

namespace {
constexpr std::size_t kMaxBytes = 2u << 20;

bool fail(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
    return false;
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
        text.remove_suffix(1);
    return text;
}

bool startsWith(std::string_view text, std::string_view prefix)
{
    return text.substr(0, prefix.size()) == prefix;
}

// KEY=value,KEY="quoted, with commas",...
std::vector<std::pair<std::string, std::string>> attributes(std::string_view text)
{
    std::vector<std::pair<std::string, std::string>> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t eq = text.find('=', at);
        if (eq == std::string_view::npos)
            break;
        std::string key(trim(text.substr(at, eq - at)));
        std::string value;
        std::size_t end = eq + 1;
        if (end < text.size() && text[end] == '"') {
            const std::size_t close = text.find('"', end + 1);
            value = std::string(text.substr(end + 1, close == std::string_view::npos ? std::string_view::npos : close - end - 1));
            end = close == std::string_view::npos ? text.size() : close + 1;
            end = std::min(text.find(',', end), text.size());
        } else {
            end = std::min(text.find(',', end), text.size());
            value = std::string(trim(text.substr(eq + 1, end - eq - 1)));
        }
        out.emplace_back(std::move(key), std::move(value));
        at = end + 1;
    }
    return out;
}

// A number as a playlist writes it; 0 when there is none (or it is not finite).
double number(const std::string &text)
{
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    return end == text.c_str() || !std::isfinite(value) ? 0 : value;
}

int whole(const std::string &text)
{
    const double value = number(text);
    return value > 0 && value < 1e6 ? static_cast<int>(value) : 0;
}

std::string attribute(const std::vector<std::pair<std::string, std::string>> &attrs, const char *key)
{
    for (const auto &[k, v] : attrs)
        if (k == key)
            return v;
    return {};
}

std::vector<std::string> codecList(const std::string &codecs)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at <= codecs.size()) {
        const std::size_t comma = std::min(codecs.find(',', at), codecs.size());
        const std::string one = lower(std::string(trim(std::string_view(codecs).substr(at, comma - at))));
        if (!one.empty())
            out.push_back(one);
        at = comma + 1;
    }
    return out;
}

// avc1.PPCCLL: the profile (PP) and level (LL) in hex; -1 if not readable.
bool avcProfile(const std::string &codec, int *profile, int *level)
{
    if (!(startsWith(codec, "avc1.") || startsWith(codec, "avc3.")) || codec.size() < 11)
        return false;
    const std::string hex = codec.substr(5, 6);
    if (hex.find_first_not_of("0123456789abcdef") != std::string::npos)
        return false;
    *profile = static_cast<int>(std::strtol(hex.substr(0, 2).c_str(), nullptr, 16));
    *level = static_cast<int>(std::strtol(hex.substr(4, 2).c_str(), nullptr, 16));
    return true;
}

bool isAac(const std::string &c)
{
    return c == "mp4a.40.2" || c == "mp4a.40.5" || c == "mp4a.40.29";
}

bool isMp3(const std::string &c)
{
    return c == "mp4a.40.34" || c == "mp4a.6b" || c == "mp4a.69" || c == "mp3";
}

std::string describeOne(const std::string &c)
{
    int profile = 0, level = 0;
    if (avcProfile(c, &profile, &level)) {
        const char *name = profile == 0x42 ? "Baseline" : profile == 0x4d ? "Main" : profile == 0x58 ? "Extended"
                         : profile == 0x64 ? "High" : profile == 0x6e ? "High 10" : profile == 0x7a ? "High 4:2:2"
                         : profile == 0xf4 ? "High 4:4:4" : nullptr;
        char text[64];
        (void)std::snprintf(text, sizeof text, "H.264 %s %d.%d", name ? name : "(unknown profile)", level / 10, level % 10);
        return text;
    }
    if (startsWith(c, "avc1") || startsWith(c, "avc3"))
        return "H.264";
    if (startsWith(c, "hvc1") || startsWith(c, "hev1"))
        return "H.265 (HEVC)";
    if (startsWith(c, "av01"))
        return "AV1";
    if (startsWith(c, "vp09") || c == "vp9")
        return "VP9";
    if (c == "mp4a.40.2")
        return "AAC-LC";
    if (c == "mp4a.40.5")
        return "HE-AAC";
    if (c == "mp4a.40.29")
        return "HE-AAC v2";
    if (isMp3(c))
        return "MP3";
    if (c == "ac-3")
        return "AC-3";
    if (c == "ec-3")
        return "E-AC-3";
    if (c == "opus")
        return "Opus";
    return c;
}

std::string join(const std::vector<std::string> &items, const char *between)
{
    std::string out;
    for (const auto &item : items)
        out += (out.empty() ? "" : between) + item;
    return out;
}
}

bool parse(std::string_view text, Playlist *playlist, std::string *error)
{
    if (text.size() > kMaxBytes)
        return fail(error, "larger than 2 MB");
    if (startsWith(text, "\xEF\xBB\xBF"))
        text.remove_prefix(3);
    Playlist p;
    bool first = true, wantVariant = false, wantSegment = false, tagged = false;
    Variant pending;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t newline = std::min(text.find('\n', at), text.size());
        const std::string_view line = trim(text.substr(at, newline - at));
        at = newline + 1;
        if (line.empty())
            continue;
        if (first) {
            if (line != "#EXTM3U")
                return fail(error, "not an HLS playlist (it does not start with #EXTM3U)");
            first = false;
            continue;
        }
        if (startsWith(line, "#EXT-X-STREAM-INF:")) {
            const auto attrs = attributes(line.substr(18));
            pending = Variant{};
            pending.bandwidth = static_cast<long long>(number(attribute(attrs, "BANDWIDTH")));
            pending.codecs = attribute(attrs, "CODECS");
            pending.frameRate = number(attribute(attrs, "FRAME-RATE"));
            const std::string resolution = attribute(attrs, "RESOLUTION");
            const std::size_t x = lower(resolution).find('x');
            if (x != std::string::npos) {
                pending.width = whole(resolution.substr(0, x));
                pending.height = whole(resolution.substr(x + 1));
            }
            p.master = true;
            wantVariant = true;
        } else if (startsWith(line, "#EXT-X-MEDIA:")) {
            if (const std::string uri = attribute(attributes(line.substr(13)), "URI"); !uri.empty())
                p.others.push_back(uri);
        } else if (startsWith(line, "#EXT-X-TARGETDURATION:")) {
            p.targetDuration = number(std::string(line.substr(22)));
            tagged = true;
        } else if (startsWith(line, "#EXTINF:")) {
            const double seconds = number(std::string(line.substr(8)));
            if (seconds > 0)
                p.duration += seconds;
            wantSegment = true;
        } else if (line == "#EXT-X-ENDLIST") {
            p.ended = true;
        } else if (startsWith(line, "#EXT-X-KEY:")) {
            const auto attrs = attributes(line.substr(11));
            const std::string method = attribute(attrs, "METHOD");
            if (!method.empty() && method != "NONE")
                p.keyMethod = method;
            if (const std::string uri = attribute(attrs, "URI"); !uri.empty() && !startsWith(uri, "skd:"))
                p.extras.push_back(uri);
        } else if (startsWith(line, "#EXT-X-MAP:")) {
            if (const std::string uri = attribute(attributes(line.substr(11)), "URI"); !uri.empty())
                p.extras.push_back(uri);
        } else if (line.front() == '#') {
            continue; // a tag that does not matter here, or a comment
        } else if (wantVariant) {
            pending.uri = std::string(line);
            p.variants.push_back(pending);
            wantVariant = false;
        } else if (wantSegment || tagged) {
            p.segments.emplace_back(line);
            wantSegment = false;
        }
    }
    if (first)
        return fail(error, "empty: not an HLS playlist");
    if (!p.master && p.segments.empty() && !tagged)
        return fail(error, "it lists neither variants nor parts");
    *playlist = std::move(p);
    return true;
}

std::string resolve(const std::string &base, const std::string &ref)
{
    const std::string l = lower(ref);
    if (startsWith(l, "http://") || startsWith(l, "https://"))
        return ref;
    const std::size_t scheme = base.find("://");
    if (scheme == std::string::npos)
        return ref;
    if (startsWith(ref, "//"))
        return base.substr(0, scheme + 1) + ref;
    const std::size_t hostEnd = std::min(base.find_first_of("/?#", scheme + 3), base.size());
    const std::string origin = base.substr(0, hostEnd);
    if (startsWith(ref, "/"))
        return origin + ref;
    const std::string path = base.substr(0, std::min(base.find_first_of("?#", hostEnd), base.size()));
    const std::size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash < hostEnd)
        return origin + "/" + ref;
    return path.substr(0, slash + 1) + ref;
}

std::string describeCodecs(const std::string &codecs)
{
    std::vector<std::string> names;
    for (const auto &c : codecList(codecs))
        names.push_back(describeOne(c));
    return join(names, " + ");
}

bool playsEverywhere(const std::string &codecs)
{
    const auto list = codecList(codecs);
    if (list.empty())
        return false;
    return std::all_of(list.begin(), list.end(), [](const std::string &c) {
        int profile = 0, level = 0;
        if (avcProfile(c, &profile, &level))
            return profile == 0x42 || profile == 0x4d || profile == 0x58 || profile == 0x64;
        return isAac(c) || isMp3(c);
    });
}

StreamCheck::StreamCheck(std::string src, std::vector<std::string> allowed)
    : src_(std::move(src)), allowed_(std::move(allowed)), next_(src_)
{
}

std::vector<std::string> StreamCheck::due(double)
{
    if (next_.empty() || asked_)
        return {};
    asked_ = true;
    return {next_};
}

void StreamCheck::problem(const std::string &line)
{
    lines_.push_back({line, true});
    state_ = State::Problem;
}

void StreamCheck::noteHost(const std::string &url)
{
    constexpr std::size_t kMaxHosts = 32; // more than any stream needs: the list is shown, and searched each time
    const std::string host = addressHost(url);
    if (!host.empty() && hosts_.size() < kMaxHosts && std::find(hosts_.begin(), hosts_.end(), host) == hosts_.end())
        hosts_.push_back(host);
}

void StreamCheck::deliver(const std::string &url, bool ok, const std::string &body, const std::string &error, double)
{
    if (url != next_ || state_ != State::Checking)
        return;
    next_.clear();
    asked_ = false;
    const bool top = url == src_;
    if (!ok) {
        problem(std::string(top ? "Cannot reach the stream: " : "Cannot reach the variant it would play: ") + error + ".");
        return;
    }
    Playlist playlist;
    std::string why;
    if (!parse(body, &playlist, &why)) {
        problem(std::string(top ? "The address is " : "The variant it would play is ") + why + ".");
        return;
    }
    noteHost(url);
    if (!playlist.master) {
        finish(playlist, url);
        return;
    }
    if (!top) {
        problem("The variant it would play is a list of variants again.");
        return;
    }
    if (playlist.variants.empty()) {
        problem("The playlist lists no variants.");
        return;
    }
    for (const auto &variant : playlist.variants)
        noteHost(resolve(url, variant.uri));
    for (const auto &other : playlist.others)
        noteHost(resolve(url, other));
    // The best one every wall plays; if there is none, the best one.
    const Variant *best = nullptr;
    for (const auto &variant : playlist.variants)
        if (playsEverywhere(variant.codecs) && (!best || variant.bandwidth > best->bandwidth))
            best = &variant;
    if (!best)
        for (const auto &variant : playlist.variants)
            if (!best || variant.bandwidth > best->bandwidth)
                best = &variant;
    chosen_ = *best;
    const std::string variant = resolve(url, chosen_.uri), host = addressHost(variant);
    // Only where the applet may go too: the playlist's server does not get to
    // send the wall to other machines.
    if (host.empty() || (host != addressHost(src_) && !hostAllowed(host, allowed_))) {
        if (!reportMissing())
            problem("The variant it would play has an address that cannot be used.");
        return;
    }
    next_ = variant;
}

// Says which hosts the applet would need; false when there are none.
bool StreamCheck::reportMissing()
{
    std::vector<std::string> missing;
    for (const auto &host : hosts_)
        if (!hostAllowed(host, allowed_))
            missing.push_back(host);
    if (missing.empty())
        return false;
    problem("It sends the player on to " + join(missing, ", ") + ", which this source does not let it reach: add hosts=" +
            join(missing, ",") + ".");
    return true;
}

void StreamCheck::finish(const Playlist &media, const std::string &mediaUrl)
{
    for (const auto &segment : media.segments)
        noteHost(resolve(mediaUrl, segment));
    for (const auto &extra : media.extras)
        noteHost(resolve(mediaUrl, extra));

    std::string what;
    if (chosen_.width > 0 && chosen_.height > 0)
        what = std::to_string(chosen_.width) + "x" + std::to_string(chosen_.height);
    if (!chosen_.codecs.empty())
        what += (what.empty() ? "" : ", ") + describeCodecs(chosen_.codecs);
    std::string length = "live";
    if (media.ended) {
        const int minutes = static_cast<int>(std::lround(media.duration / 60));
        length = minutes > 0 ? "a video of " + std::to_string(minutes) + " min" : "a short video";
    }
    lines_.push_back({"Stream: " + (what.empty() ? std::string() : what + ", ") + length + "."});

    if (chosen_.codecs.empty())
        lines_.push_back({"The playlist does not say its formats: try it in a cell."});
    else if (!playsEverywhere(chosen_.codecs))
        problem("Not every wall plays " + describeCodecs(chosen_.codecs) + ": choose a stream in H.264 and AAC.");
    else
        lines_.push_back({"Plays on every wall."});

    if (startsWith(media.keyMethod, "SAMPLE-AES") || media.keyMethod == "ISO-23001-7")
        problem("It is encrypted (" + media.keyMethod + "): a wall cannot play it.");

    reportMissing();
    if (state_ == State::Checking)
        state_ = State::Fine;
}

} // namespace ww::hls
