#include "core/layout/fit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numeric>
#include <optional>
#include <vector>

namespace ww::fitting {

namespace {

struct Candidate
{
    LayoutModel layout;
    double cost = 0; // pixels the cell's edge moves
};

// The fit by one axis: the rows (height) or the columns (width).
std::optional<Candidate> fitAxis(const LayoutModel &layout, int cellId, const Rect &area, double aspect,
                                 int minTrack, bool rows)
{
    const LayoutCell *cell = layout.findCell(cellId);
    if (!cell || aspect <= 0)
        return std::nullopt;
    const Rect r = layout.cellRect(cellId, area);
    const auto edges = rows ? layout.rowEdges(area) : layout.columnEdges(area);
    const auto first = static_cast<std::size_t>(rows ? cell->row : cell->column);
    const auto last = first + static_cast<std::size_t>(rows ? cell->rowSpan : cell->columnSpan);
    const std::size_t tracks = edges.size() - 1;
    if (last - first >= tracks)
        return std::nullopt; // nothing to take the space from, or give it to
    const double own = edges[last] - edges[first];
    const double gaps = own - (rows ? r.height : r.width); // borders inside the cell's tracks
    const double want = (rows ? r.width / aspect : r.height * aspect) + gaps;
    const double total = edges.back() - edges.front();
    const double others = total - own;
    const double left = total - want;
    if (own <= 0 || others <= 0 || want <= 0 || left <= 0)
        return std::nullopt;
    std::vector<double> sizes(tracks);
    for (std::size_t i = 0; i < tracks; ++i) {
        const double px = edges[i + 1] - edges[i];
        sizes[i] = (i >= first && i < last) ? px * want / own : px * left / others;
        if (sizes[i] < minTrack)
            return std::nullopt;
    }
    Candidate out{layout, std::abs(want - own)};
    const bool ok = rows ? out.layout.setRowWeights(sizes) : out.layout.setColumnWeights(sizes);
    if (!ok)
        return std::nullopt;
    return out;
}

std::vector<Candidate> candidates(const LayoutModel &layout, int cellId, const Rect &area, double aspect, int minTrack)
{
    std::vector<Candidate> list;
    for (const bool rows : {true, false})
        if (auto c = fitAxis(layout, cellId, area, aspect, minTrack, rows))
            list.push_back(std::move(*c));
    std::stable_sort(list.begin(), list.end(), [](const Candidate &a, const Candidate &b) { return a.cost < b.cost; });
    return list;
}

std::vector<double> normalized(const std::vector<double> &weights)
{
    const double sum = std::accumulate(weights.begin(), weights.end(), 0.0);
    std::vector<double> out(weights);
    for (double &w : out)
        w = sum > 0 ? w / sum : 1.0 / static_cast<double>(weights.size());
    return out;
}

std::vector<double> mix(const std::vector<double> &a, const std::vector<double> &b, double t)
{
    const auto na = normalized(a), nb = normalized(b);
    std::vector<double> out(na.size());
    for (std::size_t i = 0; i < na.size(); ++i)
        out[i] = std::max(LayoutModel::minWeight(), na[i] + (nb[i] - na[i]) * t);
    return out;
}

} // namespace

double mismatch(const Rect &cell, double aspect)
{
    if (cell.width <= 0 || cell.height <= 0 || aspect <= 0)
        return 0;
    return static_cast<double>(cell.width) / cell.height / aspect - 1.0;
}

std::string aspectName(double aspect)
{
    static const struct { int w, h; } common[] = {{16, 9}, {4, 3}, {21, 9}, {16, 10}, {3, 2}, {1, 1}, {9, 16}, {3, 4}};
    for (const auto &c : common)
        if (std::abs(aspect / (static_cast<double>(c.w) / c.h) - 1) < 0.015)
            return std::to_string(c.w) + ":" + std::to_string(c.h);
    char text[32];
    (void)std::snprintf(text, sizeof text, "%.2f:1", aspect);
    return text;
}

bool fitCell(LayoutModel *layout, int cellId, const Rect &area, double aspect, int minTrack)
{
    auto list = candidates(*layout, cellId, area, aspect, minTrack);
    if (list.empty())
        return false;
    *layout = std::move(list.front().layout);
    return true;
}

LayoutModel blend(const LayoutModel &from, const LayoutModel &to, double t)
{
    if (from.rows() != to.rows() || from.columns() != to.columns() || from.cells().size() != to.cells().size())
        return to;
    t = std::clamp(t, 0.0, 1.0);
    LayoutModel out = to;
    out.setRowWeights(mix(from.rowWeights(), to.rowWeights(), t));
    out.setColumnWeights(mix(from.columnWeights(), to.columnWeights(), t));
    return out;
}

namespace {

// The cells to fit, as the solver sees them: which tracks they span, the
// border pixels inside those, and the shape wanted (as a logarithm).
struct Target
{
    std::size_t c0, c1, r0, r1;
    double gapW, gapH, logShape;
    double weight = 1;
};

// A cell without a wish, and the least width and height it keeps.
struct Floor
{
    std::size_t c0, c1, r0, r1;
    double gapW, gapH, minW, minH;
};

double worstMismatch(const LayoutModel &layout, const Rect &area, const std::map<int, double> &shapes)
{
    double worst = 0;
    for (const auto &[id, shape] : shapes)
        if (layout.findCell(id))
            worst = std::max(worst, std::abs(mismatch(layout.cellRect(id, area), shape)));
    return worst;
}

// How far the wishes are off, rank by rank: the worst of those that weigh
// most (the videos) first, then the next rank, and so on.
std::vector<double> rankedWorst(const LayoutModel &layout, const Rect &area, const std::map<int, double> &shapes,
                                const FitRules &rules)
{
    std::map<double, double, std::greater<double>> byWeight;
    for (const auto &[id, shape] : shapes) {
        if (!layout.findCell(id))
            continue;
        const auto w = rules.weights.find(id);
        double &worst = byWeight[w == rules.weights.end() ? 1.0 : w->second];
        worst = std::max(worst, std::abs(mismatch(layout.cellRect(id, area), shape)));
    }
    std::vector<double> out;
    for (const auto &[weight, worst] : byWeight)
        out.push_back(worst);
    return out;
}

// -1: `a` is closer than `b` (by more than `margin`) at the first rank where
// they differ; 1: farther; 0: as close.
int compareRanked(const std::vector<double> &a, const std::vector<double> &b, double margin)
{
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i] < b[i] - margin)
            return -1;
        if (a[i] > b[i] + margin)
            return 1;
    }
    return 0;
}

std::string cellList(const std::vector<int> &ids)
{
    std::string text = ids.size() == 1 ? "Cell " : "Cells ";
    for (std::size_t i = 0; i < ids.size(); ++i)
        text += (i == 0 ? "" : i + 1 == ids.size() ? " and " : ", ") + std::to_string(ids[i]);
    return text;
}

} // namespace

namespace {
// fitAll with only the columns, only the rows, or both allowed to move.
bool solve(LayoutModel *layout, const Rect &area, const std::map<int, double> &shapes, int minTrack,
           const FitRules &rules, bool moveColumns, bool moveRows)
{
    const auto xe = layout->columnEdges(area), ye = layout->rowEdges(area);
    const std::size_t nx = xe.size() - 1, ny = ye.size() - 1;
    const double W = xe.back() - xe.front(), H = ye.back() - ye.front();
    if (W <= 0 || H <= 0)
        return false;
    std::vector<double> x0(nx), y0(ny);
    for (std::size_t i = 0; i < nx; ++i)
        x0[i] = std::max(1, xe[i + 1] - xe[i]);
    for (std::size_t i = 0; i < ny; ++i)
        y0[i] = std::max(1, ye[i + 1] - ye[i]);
    std::vector<Target> targets;
    for (const auto &[id, shape] : shapes) {
        const LayoutCell *cell = layout->findCell(id);
        if (!cell || !(shape > 0))
            continue;
        Target t{static_cast<std::size_t>(cell->column), static_cast<std::size_t>(cell->column + cell->columnSpan),
                 static_cast<std::size_t>(cell->row), static_cast<std::size_t>(cell->row + cell->rowSpan), 0, 0,
                 std::log(shape)};
        if (const auto w = rules.weights.find(id); w != rules.weights.end())
            t.weight = w->second;
        const Rect r = layout->cellRect(id, area);
        t.gapW = (xe[t.c1] - xe[t.c0]) - r.width;
        t.gapH = (ye[t.r1] - ye[t.r0]) - r.height;
        targets.push_back(t);
    }
    if (targets.empty())
        return false;
    std::vector<Floor> floors;
    if (rules.saved && rules.saved->rows() == layout->rows() && rules.saved->columns() == layout->columns())
        for (const LayoutCell &cell : layout->cells()) {
            if (shapes.count(cell.id) || !rules.saved->findCell(cell.id))
                continue;
            const Rect was = rules.saved->cellRect(cell.id, area), now = layout->cellRect(cell.id, area);
            Floor f{static_cast<std::size_t>(cell.column), static_cast<std::size_t>(cell.column + cell.columnSpan),
                    static_cast<std::size_t>(cell.row), static_cast<std::size_t>(cell.row + cell.rowSpan), 0, 0,
                    std::max(1.0, was.width * rules.keep), std::max(1.0, was.height * rules.keep)};
            f.gapW = (xe[f.c1] - xe[f.c0]) - now.width;
            f.gapH = (ye[f.r1] - ye[f.r0]) - now.height;
            floors.push_back(f);
        }

    // Unknowns: the logarithms of the track sizes (they stay positive; the
    // sizes are scaled to fill the area). What is minimised: how far each
    // video cell is from its shape, squared, plus a little for every track
    // that moves (so the lines move no more than they must), plus a lot for
    // a track below the minimum.
    const std::size_t n = nx + ny;
    std::vector<double> p(n);
    for (std::size_t i = 0; i < nx; ++i)
        p[i] = std::log(x0[i]);
    for (std::size_t i = 0; i < ny; ++i)
        p[nx + i] = std::log(y0[i]);
    std::vector<double> xs(nx), ys(ny);
    const auto sizes = [&](const std::vector<double> &q) {
        double sx = 0, sy = 0;
        for (std::size_t i = 0; i < nx; ++i)
            sx += (xs[i] = std::exp(q[i]));
        for (std::size_t i = 0; i < ny; ++i)
            sy += (ys[i] = std::exp(q[nx + i]));
        for (double &v : xs)
            v *= W / sx;
        for (double &v : ys)
            v *= H / sy;
    };
    constexpr double kMove = 0.01, kBelowFloor = 100, kTooSmall = 100;
    const auto cost = [&](const std::vector<double> &q) {
        sizes(q);
        double e = 0;
        for (const auto &t : targets) {
            double w = -t.gapW, h = -t.gapH;
            for (std::size_t i = t.c0; i < t.c1; ++i)
                w += xs[i];
            for (std::size_t i = t.r0; i < t.r1; ++i)
                h += ys[i];
            if (w <= 1 || h <= 1)
                return 1e18;
            const double d = std::log(w / h) - t.logShape;
            e += t.weight * d * d;
        }
        for (const auto &f : floors) { // below half its saved size: as bad as a too small track
            double w = -f.gapW, h = -f.gapH;
            for (std::size_t i = f.c0; i < f.c1; ++i)
                w += xs[i];
            for (std::size_t i = f.r0; i < f.r1; ++i)
                h += ys[i];
            const double narrow = std::max(0.0, (f.minW - w) / f.minW), low = std::max(0.0, (f.minH - h) / f.minH);
            e += kBelowFloor * (narrow * narrow + low * low);
        }
        for (std::size_t i = 0; i < nx; ++i) {
            const double d = std::log(xs[i] / x0[i]), small = std::max(0.0, (minTrack - xs[i]) / minTrack);
            e += kMove * d * d + kTooSmall * small * small;
        }
        for (std::size_t i = 0; i < ny; ++i) {
            const double d = std::log(ys[i] / y0[i]), small = std::max(0.0, (minTrack - ys[i]) / minTrack);
            e += kMove * d * d + kTooSmall * small * small;
        }
        return e;
    };

    // Gradient descent with a step that grows while it helps and shrinks when not.
    double e = cost(p), step = 0.5;
    std::vector<double> g(n), q(n);
    for (int it = 0; it < 600 && step > 1e-9; ++it) {
        for (std::size_t i = 0; i < n; ++i) {
            q = p;
            q[i] += 1e-6;
            const double up = cost(q);
            q[i] -= 2e-6;
            g[i] = (up - cost(q)) / 2e-6;
            if (i < nx ? !moveColumns : !moveRows)
                g[i] = 0; // these tracks stay
        }
        for (std::size_t i = 0; i < n; ++i)
            q[i] = p[i] - step * g[i];
        const double next = cost(q);
        if (next < e) {
            p = q;
            e = next;
            step *= 1.3;
        } else {
            step *= 0.5;
        }
    }
    sizes(p);
    for (double v : xs)
        if (v < minTrack - 0.5)
            return false;
    for (double v : ys)
        if (v < minTrack - 0.5)
            return false;
    LayoutModel out = *layout;
    if (!out.setColumnWeights(xs) || !out.setRowWeights(ys))
        return false;
    *layout = std::move(out);
    return true;
}

// One round of fitAll.
bool fitOnce(LayoutModel *layout, const Rect &area, const std::map<int, double> &shapes, int minTrack,
             const FitRules &rules)
{
    // Rows only, columns only, or both: the simplest that is as good as the
    // best (a cell beside a fitted one in its row keeps its shape when only
    // the rows move), and of those the one that moves the lines least. "As
    // good" goes by rank: the videos first, then the other wishes.
    struct Option
    {
        LayoutModel layout;
        std::vector<double> worst;
        double moved;
        int axes;
    };
    const auto movement = [&](const LayoutModel &l) {
        double sum = 0;
        const auto a = layout->columnEdges(area), b = l.columnEdges(area);
        const auto c = layout->rowEdges(area), d = l.rowEdges(area);
        for (std::size_t i = 0; i < a.size(); ++i)
            sum += std::abs(a[i] - b[i]);
        for (std::size_t i = 0; i < c.size(); ++i)
            sum += std::abs(c[i] - d[i]);
        return sum;
    };
    std::vector<Option> options;
    for (const auto &[columns, rows] : {std::pair{false, true}, {true, false}, {true, true}}) {
        LayoutModel trial = *layout;
        if (solve(&trial, area, shapes, minTrack, rules, columns, rows))
            options.push_back({trial, rankedWorst(trial, area, shapes, rules), movement(trial), columns && rows ? 2 : 1});
    }
    if (options.empty())
        return false;
    const Option *best = &options.front();
    for (const auto &o : options)
        if (compareRanked(o.worst, best->worst, 0) < 0)
            best = &o;
    const Option *pick = nullptr;
    for (const auto &o : options)
        if (compareRanked(o.worst, best->worst, 0.005) == 0 &&
            (!pick || o.axes < pick->axes || (o.axes == pick->axes && o.moved < pick->moved)))
            pick = &o;
    *layout = pick->layout;
    return true;
}

} // namespace

bool fitAll(LayoutModel *layout, const Rect &area, const std::map<int, double> &shapes, int minTrack,
            const FitRules &rules)
{
    // A round holds the lines back (they move no more than they must), so
    // when a new wish pushes cells that fitted, one round can leave them
    // off. More rounds, while they get closer, settle every cell at once:
    // not the newest wish first and the others never.
    LayoutModel trial = *layout;
    if (!fitOnce(&trial, area, shapes, minTrack, rules))
        return false;
    auto worst = rankedWorst(trial, area, shapes, rules);
    for (int round = 1; round < 4 && worstMismatch(trial, area, shapes) >= VideoFit::kTolerance; ++round) {
        LayoutModel next = trial;
        if (!fitOnce(&next, area, shapes, minTrack, rules))
            break;
        auto now = rankedWorst(next, area, shapes, rules);
        if (compareRanked(now, worst, 0.005) >= 0)
            break; // no closer: as good as the grid allows
        trial = std::move(next);
        worst = std::move(now);
    }
    *layout = std::move(trial);
    return true;
}

bool VideoFit::videoShown(const LayoutModel &layout, const Rect &area, int cellId, double aspect, Change *change)
{
    if (layout.adaptation() == Adaptation::Brick)
        return false; // the lines stay where they were put
    if (!(aspect > 0.2 && aspect < 5) || !layout.findCell(cellId)) {
        seen_.erase(cellId);
        return false; // no video, or not a shape a video has
    }
    // The same shape twice in a row: not a short ad or a player starting up.
    const auto last = seen_.find(cellId);
    const bool steady = last != seen_.end() && std::abs(last->second / aspect - 1) < 0.01;
    seen_[cellId] = aspect;
    if (!steady)
        return false;
    const auto known = shapes_.find(cellId);
    if (known != shapes_.end() && std::abs(known->second / aspect - 1) < 0.01)
        return false; // this video is counted already: nothing new
    if (aspect < 1 && std::abs(mismatch(layout.cellRect(cellId, area), aspect)) > kReach) {
        shapes_.erase(cellId); // a standing video far off its cell: an ad or a short, not counted
        return false;
    }
    shapes_[cellId] = aspect;
    applets_[cellId] = false;
    weights_[cellId] = kVideoWeight;
    return refit(layout, area, change);
}

bool VideoFit::appletWants(const LayoutModel &layout, const Rect &area, int cellId, double aspectMin, double aspectMax,
                           Change *change)
{
    // A Brick Wall fits nothing; an Adaptive Wall only an applet that wants
    // one shape (a range says it can live with more than one).
    if (layout.adaptation() == Adaptation::Brick || (layout.adaptation() == Adaptation::Adaptive && aspectMin != aspectMax)) {
        forget(cellId);
        return false;
    }
    if (!(aspectMin > 0.2 && aspectMax < 5 && aspectMin <= aspectMax) || !layout.findCell(cellId))
        return false;
    const Rect cell = layout.cellRect(cellId, area);
    const double now = cell.height > 0 ? static_cast<double>(cell.width) / cell.height : aspectMin;
    shapes_[cellId] = std::clamp(now, aspectMin, aspectMax); // the shape in its range nearest the cell's
    applets_[cellId] = true;
    weights_[cellId] = aspectMin == aspectMax ? kShapeWeight : kRangeWeight;
    return refit(layout, area, change);
}

bool VideoFit::refit(const LayoutModel &layout, const Rect &area, Change *change)
{
    // Every video and applet cell together: rows and columns are shared, so
    // they are fitted as one, as well as the grid allows.
    for (auto it = shapes_.begin(); it != shapes_.end();)
        it = layout.findCell(it->first) ? std::next(it) : shapes_.erase(it);
    if (!saved_ || saved_->rows() != layout.rows() || saved_->columns() != layout.columns() ||
        saved_->cells().size() != layout.cells().size())
        saved_ = layout; // the first layout since reset(): the one saved
    // Videos first, whatever it costs the other cells: they are fitted
    // alone, from the saved layout, with no floors. The cells without a
    // wish keep their share of what that leaves; the applets get the rest.
    std::map<int, double> videoShapes;
    for (const auto &[id, shape] : shapes_)
        if (const auto it = applets_.find(id); it == applets_.end() || !it->second)
            videoShapes[id] = shape;
    LayoutModel afterVideos = *saved_;
    if (!videoShapes.empty())
        fitAll(&afterVideos, area, videoShapes);
    FitRules rules;
    rules.saved = &afterVideos;
    rules.keep = layout.adaptation() == Adaptation::ShapeShifter ? 0.5 : 0.75;
    for (const auto &[id, shape] : shapes_)
        rules.weights[id] = weights_.count(id) ? weights_.at(id) : 1.0;
    const double before = worstMismatch(layout, area, shapes_);
    if (before < kTolerance)
        return false; // they all fit
    // The videos alone first; then every wish together, kept only when the
    // videos are as close as alone: the applets get what the videos leave.
    LayoutModel trial = layout;
    if (!videoShapes.empty())
        fitAll(&trial, area, videoShapes);
    if (shapes_.size() > videoShapes.size()) {
        LayoutModel together = trial;
        if (fitAll(&together, area, shapes_, 48, rules) &&
            worstMismatch(together, area, videoShapes) <= worstMismatch(trial, area, videoShapes) + 0.005)
            trial = std::move(together);
    }
    // Better: the videos closer, or as close and the wishes closer.
    const double videosBefore = worstMismatch(layout, area, videoShapes),
                 videosAfter = worstMismatch(trial, area, videoShapes);
    const bool better = videosAfter < videosBefore - 0.01 ||
                        (videosAfter <= videosBefore + 0.005 && worstMismatch(trial, area, shapes_) <= before - 0.01);
    if (!better)
        return false; // no better than it is
    std::vector<int> moved, unmet;
    bool all = true, videos = false, applets = false;
    for (const auto &[id, shape] : shapes_) {
        const double now = std::abs(mismatch(trial.cellRect(id, area), shape));
        if (std::abs(now - std::abs(mismatch(layout.cellRect(id, area), shape))) > 0.005) {
            moved.push_back(id);
            (applets_[id] ? applets : videos) = true;
        }
        all = all && now < kTolerance;
        if (now >= kTolerance)
            unmet.push_back(id);
    }
    if (moved.empty())
        return false;
    change->layout = std::move(trial);
    change->cells = moved;
    change->unmet = unmet;
    const bool one = moved.size() == 1;
    change->message = cellList(moved) + (all ? (one ? " now fits its " : " now fit their ")
                                             : (one ? " fits its " : " fit their "));
    if (one)
        change->message += aspectName(shapes_[moved.front()]) + (applets ? " applet" : " video");
    else
        change->message += videos && applets ? "videos and applets" : applets ? "applets" : "videos";
    change->message += all ? "." : " as well as the grid allows.";
    for (const int id : unmet)
        change->message += " Cell " + std::to_string(id) + "'s " + aspectName(shapes_[id]) +
                           (applets_[id] ? " applet" : " video") + " did not get room.";
    change->message += " To keep it: F10, then Save.";
    return true;
}

int linesThatFit(int cellHeight, int fontSize)
{
    return fontSize > 0 ? static_cast<int>(cellHeight / (fontSize * 1.25)) : 0;
}

} // namespace ww::fitting
