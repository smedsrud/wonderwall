#pragma once

// The built-in news app (catalog command ["wonderwall:rss", URL, ...]).
// It suits itself to its cell:
//  - a narrow or low cell: a classic ticker, headlines scrolling right to left;
//  - a bigger cell: a carousel, one story at a time (source, time, headline,
//    summary), sliding on to the next every few seconds, with dots that show
//    where in the feed it is.
// Drawn by WonderWall itself; the platform fetches the feeds.

#include "core/feed/rss.h"
#include "core/ui/display_list.h"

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
class TickerSource
{
public:
    static constexpr double kRefreshSeconds = 600;
    static constexpr double kRetrySeconds = 60;

    explicit TickerSource(std::vector<std::string> urls);

    // Addresses to fetch now; each is returned once until it is delivered.
    std::vector<std::string> due(double now);
    void deliver(const std::string &url, bool ok, const std::string &body, const std::string &error, double now);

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
    std::vector<Source> sources_;
    std::vector<feed::Item> items_;
};

// Helpers, exposed for tests.
std::vector<std::string> wrapText(const std::string &text, int maxChars, int maxLines);
std::string shortDate(const std::string &date); // "Wed, 16 Dec 2026 18:05:00 +0100" -> "16 Dec 18:05"
std::string utf8Slice(const std::string &text, int first, int count); // by code points

} // namespace ww::ui
