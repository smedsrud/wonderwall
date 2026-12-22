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

// May the wall fetch `logo`, an address that the feed at `feedUrl` named?
// The address comes from whoever serves the feed, so it may only point where
// the feed itself could: never a local file (unless the feed is a local file
// the administrator chose), never down from https to http, and only the
// feed's own site or one under the same domain (static.nrk.no for
// www.nrk.no). A feed cannot make the wall read its files or ask other
// machines on its network.
bool logoAllowed(const std::string &feedUrl, const std::string &logo);

// May the wall follow a redirect from `from` to `to` (an absolute address)?
// Asked by the platform for every step, since where it leads is decided by
// the server, not the administrator. http(s) only, never from https down to
// http. With `keepTo` (a feed's address, for its logo) only where
// logoAllowed lets that feed's logo be. Else any public host, but not another
// machine by its number or a name of the local network. It judges the address
// as written: a public name that leads to a local machine is not seen here.
bool redirectAllowed(const std::string &keepTo, const std::string &from, const std::string &to);

constexpr int kMaxRedirects = 5;
constexpr int kFetchSeconds = 20; // for the whole fetch, redirects included

} // namespace ww::feed
