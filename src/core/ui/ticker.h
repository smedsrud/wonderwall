#pragma once

// The built-in news app (catalog command ["wonderwall:rss", URL, ...]).
// It suits itself to its cell:
//  - a narrow or low cell: a classic ticker, headlines scrolling right to left;
//  - a bigger cell: a carousel, one story at a time (source, time, headline,
//    summary), sliding on to the next every few seconds, with dots that show
//    where in the feed it is. The source is the feed's own name and logo
//    (RSS <image>, Atom <logo>, else the site's icon; a PNG), in the
//    wall's small text, so a story is known by where it comes from while
//    every feed looks the same.
// With the wall's typography (ui::setWallTypography) its text has the
// wall's sizes: headline display (or body when it does not fit), summary
// body (or small), source and time small.
// Drawn by WonderWall itself; the platform fetches the feeds.

#include "core/feed/fetcher.h"
#include "core/feed/rss.h"
#include "core/ui/display_list.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ww::ui {

bool isTickerCommand(const std::vector<std::string> &command);
// The feed addresses of a ticker command (everything after the first word).
std::vector<std::string> tickerUrls(const std::vector<std::string> &command);

enum class TickerStyle { Ticker, Carousel };
TickerStyle tickerStyle(const Rect &area);

inline constexpr double kCarouselSeconds = 9.0;   // one story on screen
inline constexpr double kCarouselSlide = 0.7;     // the slide to the next one

// Draws the cell at time `seconds` (any steady clock; only differences
// matter). With no items yet, `status` is shown instead ("Fetching ...").
void renderTicker(DisplayList *out, const Rect &area, const std::vector<feed::Item> &items,
                  const std::string &status, double seconds, FontMeasure measure);

// True while the picture moves (always for a ticker, during the slide for a
// carousel): the platform then redraws about 30 times a second, otherwise
// once a second is enough.
bool tickerAnimating(const Rect &area, std::size_t items, double seconds);

// The feeds of one ticker cell: what to fetch when, and what to show. The
// platform downloads (asynchronously) whatever due() returns and hands the
// result to deliver(). Feeds refresh every 10 minutes; a failed fetch is
// tried again after a minute and the stories already shown stay up.
class TickerSource final : public feed::Fetcher
{
public:
    static constexpr double kRefreshSeconds = 600;
    static constexpr double kRetrySeconds = 60;

    explicit TickerSource(std::vector<std::string> urls);

    // Addresses to fetch now (the feeds, and their logos once a feed names
    // one); each is returned once until it is delivered.
    std::vector<std::string> due(double now) override;
    void deliver(const std::string &url, bool ok, const std::string &body, const std::string &error,
                 double now) override;
    const char *what() const noexcept override { return "feed"; }
    std::string keepTo(const std::string &url) const override;

    const std::vector<feed::Item> &items() const noexcept { return items_; }
    // What to show while there are no stories.
    std::string status() const;

private:
    struct Source {
        std::string url;
        std::vector<feed::Item> items;
        std::string error;
        double next = 0;
        bool pending = false;
        bool answered = false;
    };
    // A feed's logo: the first of its candidates that is a PNG. The feed's
    // own (RSS <image>, Atom <logo>), then its site's apple-touch-icon.png
    // and favicon.ico (often a PNG): nobody has to say where a logo is.
    struct Logo {
        std::vector<std::string> candidates;
        std::size_t tried = 0; // the candidate fetched now, or next
        bool pending = false;
        double next = 0;
        std::shared_ptr<const image::Rgba> picture;
    };
    std::vector<Source> sources_;
    std::map<std::string, Logo> logos_; // by the feed's address
    std::vector<feed::Item> items_;
    void gather(); // items_ from the sources, with their logos
};

// Helpers, exposed for tests.
std::vector<std::string> wrapText(const std::string &text, int maxChars, int maxLines);
std::string shortDate(const std::string &date); // "Wed, 16 Dec 2026 18:05:00 +0100" -> "16 Dec 18:05"
std::string utf8Slice(const std::string &text, int first, int count); // by code points

} // namespace ww::ui
