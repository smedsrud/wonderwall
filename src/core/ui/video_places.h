#pragma once

// Where a video in a web cell was: a page that loads again (a restarted
// cell, WonderWall started again, the source back in a cell later) goes on
// from there. Kept by the source's address, with the video's length, so only the
// same video is moved there (not an ad before it, nor another video the page
// shows later). Live streams have no length and are not kept. Standard
// library only; the platform stores toJson() in a small file.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ww::ui {

class VideoPlaces
{
public:
    struct Place
    {
        double time = 0;     // seconds into the video
        double duration = 0; // the video's length, seconds
    };

    // Shorter videos are not kept (ads, previews).
    static constexpr double kMinDuration = 120;
    // So many seconds from the start or the end, the video starts from the
    // start again: barely begun, or seen to the end.
    static constexpr double kMargin = 15;
    static constexpr std::size_t kMaxPlaces = 50;
    static constexpr std::int64_t kMaxAgeSeconds = 30LL * 24 * 3600;

    // The page at `address` plays a video at `time` of `duration` seconds;
    // `now` is the wall clock (seconds). Returns true if what is kept changed.
    bool remember(const std::string &address, double time, double duration, std::int64_t now);
    std::optional<Place> placeFor(const std::string &address) const;

    std::string toJson() const;
    // Reads what toJson() wrote; entries older than kMaxAgeSeconds are left
    // out. A broken file gives an empty list (false).
    bool fromJson(const std::string &text, std::int64_t now);

private:
    struct Entry
    {
        std::string address;
        Place place;
        std::int64_t when = 0;
    };
    std::vector<Entry> entries_; // the most recent first
};

} // namespace ww::ui
