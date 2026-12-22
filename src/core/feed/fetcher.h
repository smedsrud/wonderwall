#pragma once

// Something in the core that needs addresses fetched: the news ticker's
// feeds and logos, Admin View's stream test. The platform fetches them (curl
// on Linux, WinHTTP on Windows, NSURLSession on macOS), at most 8 MB each,
// and hands the answer back on its main thread.

#include <string>
#include <vector>

namespace ww::feed {

class Fetcher
{
public:
    virtual ~Fetcher() = default;
    // What it fetches, for the log: "feed", "stream test".
    virtual const char *what() const noexcept = 0;
    // The addresses to fetch now; each is returned once until it is delivered.
    virtual std::vector<std::string> due(double now) = 0;
    // What came back (`ok` false: `error` says why).
    virtual void deliver(const std::string &url, bool ok, const std::string &body, const std::string &error,
                         double now) = 0;
    // For feed::redirectAllowed: the feed whose site redirects of `url` must
    // stay on (a logo's); empty: none in particular.
    virtual std::string keepTo(const std::string &url) const
    {
        (void)url;
        return {};
    }
};

} // namespace ww::feed
