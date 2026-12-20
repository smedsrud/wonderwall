#pragma once

// Fitting cells to a picture's shape (a video's width / height), for Admin
// View's "Fit 16:9" button, the snapping of grid lines and the wall that
// fits a cell to the video it plays. Standard library only.

#include "core/layout/layout_model.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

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

// Track sizes that fit every cell in `shapes` (cell -> shape) as well as
// the grid allows, all at once: cells in a row share its height and cells
// in a column its width, so they are solved together. The lines move no
// more than they must, and no track gets below `minTrack` pixels. Where
// not every cell can fit (two videos corner to corner on a 16:10 screen),
// they share what is off. false: no layout without too small tracks.
//
// The rules when not every wish can be met (`rules`): a wish weighs as its
// weight says (1 when not given), and with the layout as saved, a cell
// without a wish keeps at least `keep` of its saved width and height:
// the wishes do not take what is left of the others.
struct FitRules
{
    std::map<int, double> weights;     // cell -> how much its wish counts
    const LayoutModel *saved = nullptr; // the layout as saved: cells without a wish keep `keep` of it
    double keep = 0.5;                  // of their saved width and height
};
bool fitAll(LayoutModel *layout, const Rect &area, const std::map<int, double> &shapes, int minTrack = 48,
            const FitRules &rules = FitRules{});

// The wall's side: a web cell reports the shape of the video that fills it.
// A new video off its cell by more than 3 % (however far, unless it
// stands: a 9:16 video 50 % off is taken for an ad or a short) makes
// every video cell be fitted again, together (fitAll). When not all can
// fit, the rules are fixed: a video counts most, then an applet that wants
// one shape, then one that is happy within a range; and no cell without a
// wish gets below half its saved size. All this as the layout's
// adaptation() says: a Brick Wall fits nothing, an Adaptive Wall videos and
// one-shape applets only, keeping three quarters of the other cells.
// Nothing happens again for a video already counted, so the cells settle.
class VideoFit
{
public:
    static constexpr double kTolerance = 0.03; // closer than this is a fit
    static constexpr double kReach = 0.5;      // a standing video (an ad?) further off than this is not counted
    static constexpr double kVideoWeight = 4, kShapeWeight = 2, kRangeWeight = 1; // applets that share what is off

    struct Change
    {
        LayoutModel layout;
        std::string message;    // for the person at the wall
        std::vector<int> cells; // the cells that change shape (they light up)
        std::vector<int> unmet; // the cells whose wish did not get room (said in the message)
    };

    // Cell `cellId` shows a video of shape `aspect` filling it (0: none).
    // A shape counts when it is reported twice in a row (not a short ad).
    // true: the layout should become `change->layout`.
    bool videoShown(const LayoutModel &layout, const Rect &area, int cellId, double aspect, Change *change);
    // Cell `cellId` runs an applet that would like a shape between
    // `aspectMin` and `aspectMax` (its app.json size.aspect; equal: one
    // shape). It counts at once, as the shape in the range nearest the
    // cell's own, and is fitted together with every video and applet: a
    // wish, not an order, so it gets the same treatment as the others.
    bool appletWants(const LayoutModel &layout, const Rect &area, int cellId, double aspectMin, double aspectMax,
                     Change *change);
    // The cells with a wish now: a video's shape, or the shape in an
    // applet's range nearest its cell. For Admin View.
    std::map<int, double> wishes() const { return shapes_; }
    // Only the videos (Admin View knows the applets' wishes from the profile).
    std::map<int, double> videos() const
    {
        std::map<int, double> out;
        for (const auto &[id, shape] : shapes_)
            if (const auto it = applets_.find(id); it == applets_.end() || !it->second)
                out[id] = shape;
        return out;
    }
    // The cell's page stopped, or a new profile came: fit again next time.
    void forget(int cellId)
    {
        shapes_.erase(cellId);
        seen_.erase(cellId);
        applets_.erase(cellId);
        weights_.erase(cellId);
    }
    void reset()
    {
        shapes_.clear();
        seen_.clear();
        applets_.clear();
        weights_.clear();
        saved_.reset();
    }

private:
    bool refit(const LayoutModel &layout, const Rect &area, Change *change);
    std::map<int, double> shapes_; // cell -> the shape of the video it plays (counted in the fit)
    std::map<int, double> seen_;   // cell -> the shape it reported last
    std::map<int, bool> applets_;  // cell -> its shape is an applet's wish, not a video
    std::map<int, double> weights_; // cell -> how much its wish counts (kVideoWeight ...)
    std::optional<LayoutModel> saved_; // the layout before anything was fitted: cells without a wish keep some of it
};

// How many lines of text at `fontSize` pixels fit in a cell this high
// (lines are 1.25 times the font size, as in wall.css).
int linesThatFit(int cellHeight, int fontSize);

} // namespace ww::fitting
