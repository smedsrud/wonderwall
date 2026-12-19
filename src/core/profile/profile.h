#pragma once

// A WonderWall profile: the grid layout plus which application runs in each
// cell. Standard library only; reading and writing files is the platform's job.
//
// {
//   "version": 1,
//   "restart": true,
//   "textSize": 28,                     (optional: the wall's text size in px)
//   "layout": { ...LayoutModel JSON... },
//   "apps": [ { "cell": 1, "app": "browser" },
//             { "cell": 2, "name": "Clock", "command": ["xclock"] } ]
// }
//
// Each app either refers to the catalog in settings.json ("app", preferred)
// or carries its own "command" (only if settings allow custom commands).
// "command" is an argv list, never a shell string, so no quoting rules or
// shell expansion are involved on any platform.

#include "core/layout/layout_model.h"

#include <string>
#include <vector>

namespace ww {

struct AppSpec
{
    int cell = 0;
    std::string name;
    std::string appId;                // catalog reference; command filled in by resolveApps()
    std::vector<std::string> command; // argv
    std::string problem;              // set by resolveApps(); not saved
    // An applet's wishes for its cell (its app.json "size"), set by
    // resolveApps(); not saved. 0: no wish.
    double aspectMin = 0, aspectMax = 0; // width / height it would like, as a range
    int minLines = 0;                    // lines of text it needs at its text level
    int textLevel = 1;                   // ui::TextLevel of those lines (0 display, 1 body, 2 small)
};

struct Profile
{
    LayoutModel layout;
    bool restart = true;
    // The wall's text size in pixels (ui::typographyFor); 0: made from the
    // screen's height. A property of the screen and the room it is in.
    int textSize = 0;
    std::vector<AppSpec> apps;

    const AppSpec *appForCell(int cellId) const noexcept;

    bool validate(std::string *error = nullptr) const;
    std::string toJson() const;
    static bool fromJson(const std::string &text, Profile *out, std::string *error = nullptr);
};

} // namespace ww
