#include "core/layout/fit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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
    std::snprintf(text, sizeof text, "%.2f:1", aspect);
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

bool VideoFit::videoShown(const LayoutModel &layout, const Rect &area, int cellId, double aspect, Change *change)
{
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
    if (const auto it = fitted_.find(cellId); it != fitted_.end() && std::abs(it->second / aspect - 1) < 0.01)
        return false; // fitted to this shape already: it stays as it is
    const double off = mismatch(layout.cellRect(cellId, area), aspect);
    if (std::abs(off) < kTolerance) {
        fitted_[cellId] = aspect; // fits as it is
        return false;
    }
    if (std::abs(off) > kReach)
        return false;
    for (auto &candidate : candidates(layout, cellId, area, aspect, 48)) {
        bool spoils = false; // another fitted cell no longer fits
        for (const auto &[other, shape] : fitted_) {
            if (other == cellId || !layout.findCell(other))
                continue;
            const double before = std::abs(mismatch(layout.cellRect(other, area), shape));
            const double after = std::abs(mismatch(candidate.layout.cellRect(other, area), shape));
            spoils = spoils || after > std::max(kTolerance, before + 0.005);
        }
        if (spoils)
            continue;
        fitted_[cellId] = aspect;
        change->layout = std::move(candidate.layout);
        change->message = "Cell " + std::to_string(cellId) + " now fits its " + aspectName(aspect) +
                          " video. To keep it: F10, then Save.";
        return true;
    }
    return false;
}

} // namespace ww::fitting
