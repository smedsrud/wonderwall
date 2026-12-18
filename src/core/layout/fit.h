#pragma once

// Fitting cells to a picture's shape (a video's width / height), for Admin
// View's "Fit 16:9" button, the snapping of grid lines and the wall that
// fits a cell to the video it plays. Standard library only.

#include "core/layout/layout_model.h"

#include <map>
#include <string>

namespace ww::fitting {

constexpr double kVideo = 16.0 / 9.0;

// How far a cell is from a shape: its width / height divided by `aspect`,
// minus one. 0: a perfect fit; > 0 too wide; < 0 too tall.
double mismatch(const Rect &cell, double aspect);

// "16:9", "4:3", "21:9", ... or "2.39:1" for a shape without a common name.
std::string aspectName(double aspect);

// Gives cell `cellId`, laid out in `area`, the shape `aspect` by changing the
// height of its rows (the other rows share what is left, keeping their
// proportions) or the width of its columns: whichever moves fewer pixels.
// No track ends up below `minTrack` pixels. false: it cannot be done (the
// cell spans the whole area both ways, or the others would get too small);
// the layout is then unchanged.
bool fitCell(LayoutModel *layout, int cellId, const Rect &area, double aspect, int minTrack = 48);

// The layout part way from `from` to `to` (same cells, other track sizes):
// t = 0 is `from`, 1 is `to`. For animating a change.
LayoutModel blend(const LayoutModel &from, const LayoutModel &to, double t);

// The wall's side: a web cell reports the shape of the video that fills it.
// When the cell is a little off (more than 3 %, less than 50 %), the layout
// changes so it fits, once per cell and shape: a cell fitted before keeps
// its fit, and a change that would spoil another fitted cell is not made.
class VideoFit
{
public:
    static constexpr double kTolerance = 0.03; // closer than this is a fit
    static constexpr double kReach = 0.5;      // further off than this: the cell is meant that way

    struct Change
    {
        LayoutModel layout;
        std::string message; // for the person at the wall
    };

    // Cell `cellId` shows a video of shape `aspect` filling it (0: none).
    // A shape counts when it is reported twice in a row (not a short ad).
    // true: the layout should become `change->layout`.
    bool videoShown(const LayoutModel &layout, const Rect &area, int cellId, double aspect, Change *change);
    // The cell's page stopped, or a new profile came: fit again next time.
    void forget(int cellId)
    {
        fitted_.erase(cellId);
        seen_.erase(cellId);
    }
    void reset()
    {
        fitted_.clear();
        seen_.clear();
    }

private:
    std::map<int, double> fitted_; // cell -> the shape it fits
    std::map<int, double> seen_;   // cell -> the shape it reported last
};

} // namespace ww::fitting
