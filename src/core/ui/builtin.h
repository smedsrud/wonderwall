#pragma once

// The built-in tools as the wall shows them in a cell: which one, and when
// it has to be drawn again. The same on every platform, whose cells derive
// from BuiltinCell; the platform only paints the display list.

#include "core/ui/display_list.h"
#include "core/ui/globe.h"
#include "core/ui/ticker.h"

#include <memory>

namespace ww::ui {

struct BuiltinCell
{
    bool clock = false;         // the built-in clock is shown (no process)
    bool clockTenths = false;   // ... with tenths of a second
    bool countdown = false;     // the built-in countdown is shown (no process)
    double countdownTarget = 0; // its target, seconds since 1970
    double countdownWindow = 0; // seconds over which its digits turn red
    bool incidents = false;     // the built-in "days without incidents" sign is shown
    std::shared_ptr<TickerSource> ticker; // the built-in news app ("wonderwall:rss", URL...)
    std::shared_ptr<GlobeSource> globe;   // the built-in globe ("wonderwall:globe", OPTION...)
    bool moving = false;        // it moved in the last frame (see nextFrame)

    bool showsBuiltin() const noexcept { return clock || countdown || incidents || ticker || globe; }
    // A clock without tenths: drawn again when the second changes.
    bool ticksEachSecond() const noexcept { return clock && !clockTenths; }
    // Shows no built-in tool any more. A fetch still under way finds no
    // ticker and is dropped.
    void clearBuiltin() { *this = BuiltinCell{}; }
};

// Draws the cell's tool filling `area`; nothing when it shows none.
// `seconds` is the wall's steady clock, `font` the wall's own small font.
void renderBuiltin(DisplayList *out, const Rect &area, const BuiltinCell &cell, double seconds,
                   const FontMetrics &font, FontMeasure measure);

// True for a tool that moves now or may move later without anything else
// happening: the platform keeps its frame timer.
bool mayMove(const BuiltinCell &cell);

// Called about 30 times a second: true when the cell must be drawn again.
// It says so once more after the movement ends, so it ends in place.
bool nextFrame(BuiltinCell *cell, const Rect &area, double seconds);

} // namespace ww::ui
