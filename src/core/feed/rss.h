#pragma once

// News feeds for the built-in ticker: the items of an RSS 2.0, RSS 1.0
// (RDF) or Atom document. Standard library only; fetching is the platform's
// job (curl on Linux, WinHTTP on Windows, NSURLSession on macOS).

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ww::image {
struct Rgba;
}

namespace ww::feed {

struct Item
{
    std::string title;   // plain text
    std::string summary; // description / summary / content, markup removed
    std::string date;    // as the feed writes it (pubDate, updated, dc:date)
    std::string source;  // the feed's own title
    std::string logo;    // the feed's own logo (an address), if it has one
    std::shared_ptr<const image::Rgba> logoPicture; // the logo, once fetched (ui::TickerSource); may be empty
};

struct Feed
{
    std::string title;
    std::string logo; // RSS <image><url>, Atom <logo> (or <icon>): an address; may be empty
    std::vector<Item> items;
};

// Parses a feed. Text is plain UTF-8: entities and CDATA decoded, HTML
// removed, whitespace collapsed. Returns false (and says why) if the text is
// not a feed at all. At most `maxItems` items; documents over `maxBytes`
// are refused.
bool parse(std::string_view xml, Feed *feed, std::string *error = nullptr, std::size_t maxItems = 100,
           std::size_t maxBytes = 8u << 20);

// "file:///path/feed.xml" -> "/path/feed.xml" (Windows: "file:///C:/x.xml" ->
// "C:/x.xml"); empty for every other address. Lets a kiosk show a local feed.
std::string filePathOf(const std::string &url);

} // namespace ww::feed
