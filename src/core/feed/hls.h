#pragma once

// HLS (.m3u8) playlists, read to test a stream before it goes on the wall:
// which resolutions and formats it has, whether every wall can play it, and
// which hosts the player will be sent to. Playing is the cell's browser's
// job (the TV applet); this only reads the playlists. Standard library only.

#include "core/feed/fetcher.h"

#include <string>
#include <string_view>
#include <vector>

namespace ww::hls {

struct Variant
{
    long long bandwidth = 0; // bits per second
    int width = 0, height = 0;
    double frameRate = 0;
    std::string codecs; // as the playlist writes it: "avc1.64001f,mp4a.40.2"
    std::string uri;    // as written (relative or absolute)
};

struct Playlist
{
    bool master = false;           // lists variants (EXT-X-STREAM-INF), not parts
    std::vector<Variant> variants; // master
    std::vector<std::string> others; // master: other playlists (EXT-X-MEDIA audio, subtitles)
    std::vector<std::string> segments; // media playlist: its parts, as written
    std::vector<std::string> extras;   // media playlist: keys and init sections (EXT-X-KEY, EXT-X-MAP)
    double targetDuration = 0;
    double duration = 0;           // the parts together, seconds
    bool ended = false;            // EXT-X-ENDLIST: a video with an end, not live
    std::string keyMethod;         // EXT-X-KEY METHOD (NONE, AES-128, SAMPLE-AES ...); empty: none
};

// Reads a playlist; false (and why) if the text is not one. At most 2 MB.
bool parse(std::string_view text, Playlist *playlist, std::string *error = nullptr);

// `ref` (as a playlist writes it) against the playlist's own address.
std::string resolve(const std::string &base, const std::string &ref);

// "avc1.64001f,mp4a.40.2" -> "H.264 High 3.1 + AAC-LC".
std::string describeCodecs(const std::string &codecs);
// The codecs every wall plays (H.264 up to High, AAC, MP3): Safari's engine
// on the Mac and Chrome or Edge elsewhere. False for none given.
bool playsEverywhere(const std::string &codecs);

// The test of one stream for Admin View: fetches the playlist at `src`,
// and for a master playlist the variant the wall will most likely play.
// `allowed` are the hosts the applet may reach (core/applet appletHosts).
class StreamCheck final : public feed::Fetcher
{
public:
    enum class State { Checking, Fine, Problem };

    StreamCheck(std::string src, std::vector<std::string> allowed);

    std::vector<std::string> due(double now) override;
    void deliver(const std::string &url, bool ok, const std::string &body, const std::string &error,
                 double now) override;
    const char *what() const noexcept override { return "stream test"; }

    State state() const noexcept { return state_; }
    // What it found, one line each, for the people setting up the wall.
    struct Line
    {
        std::string text;
        bool problem = false;
    };
    const std::vector<Line> &lines() const noexcept { return lines_; }
    const std::string &src() const noexcept { return src_; }
    const std::vector<std::string> &allowed() const noexcept { return allowed_; }

private:
    void finish(const Playlist &media, const std::string &mediaUrl);
    void problem(const std::string &line);
    void noteHost(const std::string &url);
    bool reportMissing();

    std::string src_;
    std::vector<std::string> allowed_;
    std::string next_;      // the address to fetch next; empty: none
    bool asked_ = false;    // next_ was handed out
    State state_ = State::Checking;
    std::vector<Line> lines_;
    Variant chosen_;        // the variant tested (master playlists)
    std::vector<std::string> hosts_; // every host the playlists send the player to
};

} // namespace ww::hls
