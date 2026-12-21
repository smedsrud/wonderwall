#include "core/layout/layout_model.h"

#include "core/image/image.h"
#include "core/json/json.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace ww {

const char *adaptationName(Adaptation a) noexcept
{
    return a == Adaptation::Brick ? "brick" : a == Adaptation::ShapeShifter ? "shapeshifter" : "adaptive";
}

const char *adaptationLabel(Adaptation a) noexcept
{
    return a == Adaptation::Brick ? "Brick Wall" : a == Adaptation::ShapeShifter ? "Shape Shifter" : "Adaptive Wall";
}

bool parseAdaptation(const std::string &name, Adaptation *out) noexcept
{
    for (const Adaptation a : {Adaptation::Brick, Adaptation::Adaptive, Adaptation::ShapeShifter})
        if (name == adaptationName(a)) {
            *out = a;
            return true;
        }
    return false;
}

namespace {
constexpr int kMaxTracks = LayoutModel::maxTracks();
constexpr int kMaxCells = LayoutModel::maxCells();
constexpr double kMinWeight = LayoutModel::minWeight();

bool positiveFinite(double value)
{
    return std::isfinite(value) && value > 0.0;
}

bool validWeight(double value)
{
    return std::isfinite(value) && value >= kMinWeight;
}

std::string formatWeight(double value)
{
    return json::formatNumber(value);
}

bool sameEdge(const LayoutCell &a, const LayoutCell &b, Orientation *orientation)
{
    if (a.row == b.row && a.rowSpan == b.rowSpan &&
        (a.column + a.columnSpan == b.column || b.column + b.columnSpan == a.column)) {
        *orientation = Orientation::Horizontal;
        return true;
    }
    if (a.column == b.column && a.columnSpan == b.columnSpan &&
        (a.row + a.rowSpan == b.row || b.row + b.rowSpan == a.row)) {
        *orientation = Orientation::Vertical;
        return true;
    }
    return false;
}
}

LayoutModel::LayoutModel()
    : LayoutModel(1, 1)
{
}

LayoutModel::LayoutModel(int rowCount, int columnCount)
{
    setDimensions(std::clamp(rowCount, 1, kMaxTracks), std::clamp(columnCount, 1, kMaxTracks));
}

LayoutModel LayoutModel::standardThreeCell()
{
    LayoutModel model(2, 2);
    model.cells_ = {
        {1, 0, 0, 2, 1, {}},
        {2, 0, 1, 1, 1, {}},
        {3, 1, 1, 1, 1, {}}
    };
    return model;
}

void LayoutModel::setError(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
}

bool LayoutModel::setDimensions(int rowCount, int columnCount, std::string *error)
{
    if (rowCount < 1 || rowCount > kMaxTracks ||
        columnCount < 1 || columnCount > kMaxTracks) {
        setError(error, "Rows and columns must be between 1 and " + std::to_string(kMaxTracks) + ".");
        return false;
    }

    std::vector<double> newRows(static_cast<std::size_t>(rowCount), 1.0);
    std::vector<double> newColumns(static_cast<std::size_t>(columnCount), 1.0);
    std::vector<LayoutCell> newCells;
    newCells.reserve(static_cast<std::size_t>(rowCount) * static_cast<std::size_t>(columnCount));
    int id = 1;
    for (int row = 0; row < rowCount; ++row) {
        for (int column = 0; column < columnCount; ++column)
            newCells.push_back({id++, row, column, 1, 1, {}});
    }

    rowWeights_ = std::move(newRows);
    columnWeights_ = std::move(newColumns);
    cells_ = std::move(newCells);
    return true;
}

bool LayoutModel::replaceWeights(std::vector<double> *target, const std::vector<double> &weights,
                                 const char *axis, std::string *error)
{
    if (weights.size() != target->size()) {
        setError(error, std::string(axis) + " weight count does not match the grid.");
        return false;
    }
    for (double weight : weights) {
        if (!validWeight(weight)) {
            setError(error, std::string(axis) + " weights must be finite and at least " + formatWeight(kMinWeight) + ".");
            return false;
        }
    }
    *target = weights;
    return true;
}

bool LayoutModel::setRowWeights(const std::vector<double> &weights, std::string *error)
{
    return replaceWeights(&rowWeights_, weights, "Row", error);
}

bool LayoutModel::setColumnWeights(const std::vector<double> &weights, std::string *error)
{
    return replaceWeights(&columnWeights_, weights, "Column", error);
}

bool LayoutModel::resizeDivider(std::vector<double> *weights, int divider, double firstWeight,
                                double secondWeight, const char *axis, std::string *error)
{
    if (divider < 0 || divider + 1 >= static_cast<int>(weights->size()) ||
        !positiveFinite(firstWeight) || !positiveFinite(secondWeight)) {
        setError(error, "Invalid " + std::string(axis) + " divider or track weights.");
        return false;
    }
    const double total = (*weights)[static_cast<std::size_t>(divider)] + (*weights)[static_cast<std::size_t>(divider) + 1];
    const double requested = firstWeight + secondWeight;
    if (!positiveFinite(total) || !positiveFinite(requested)) {
        setError(error, "Divider resize would create an invalid track.");
        return false;
    }
    // Keep both tracks at least kMinWeight so a divider can never be dragged
    // far enough to make a track effectively invisible.
    if (total < 2.0 * kMinWeight) {
        setError(error, "Tracks are too small to resize.");
        return false;
    }
    const double first = std::clamp(total * firstWeight / requested, kMinWeight, total - kMinWeight);
    // total - first can round to just below kMinWeight; clamp it as well.
    // The combined weight may then drift by one ulp, which is harmless.
    (*weights)[static_cast<std::size_t>(divider)] = first;
    (*weights)[static_cast<std::size_t>(divider) + 1] = std::max(total - first, kMinWeight);
    return true;
}

bool LayoutModel::resizeColumnDivider(int divider, double firstWeight, double secondWeight,
                                      std::string *error)
{
    return resizeDivider(&columnWeights_, divider, firstWeight, secondWeight, "column", error);
}

bool LayoutModel::resizeRowDivider(int divider, double firstWeight, double secondWeight,
                                   std::string *error)
{
    return resizeDivider(&rowWeights_, divider, firstWeight, secondWeight, "row", error);
}

int LayoutModel::nextCellId() const noexcept
{
    int id = 1;
    for (const auto &cell : cells_)
        id = std::max(id, cell.id + 1);
    return id;
}

int LayoutModel::indexOfCell(int cellId) const noexcept
{
    for (std::size_t i = 0; i < cells_.size(); ++i) {
        if (cells_[i].id == cellId)
            return static_cast<int>(i);
    }
    return -1;
}

bool LayoutModel::insertTrack(Orientation orientation, int index, std::string *error)
{
    const bool columns = orientation == Orientation::Horizontal;
    std::vector<double> &weights = columns ? columnWeights_ : rowWeights_;
    if (index < 0 || index >= static_cast<int>(weights.size())) {
        setError(error, "Track index is out of range.");
        return false;
    }
    if (static_cast<int>(weights.size()) >= kMaxTracks) {
        setError(error, "The grid already has the maximum of " + std::to_string(kMaxTracks) + " tracks.");
        return false;
    }
    if (weights[static_cast<std::size_t>(index)] < 2.0 * kMinWeight) {
        setError(error, "Track is too small to split.");
        return false;
    }

    LayoutModel candidate = *this;
    std::vector<double> &targetWeights = columns ? candidate.columnWeights_ : candidate.rowWeights_;
    const double half = targetWeights[static_cast<std::size_t>(index)] / 2.0;
    targetWeights[static_cast<std::size_t>(index)] = half;
    targetWeights.insert(targetWeights.begin() + index + 1, half);

    for (auto &cell : candidate.cells_) {
        int &start = columns ? cell.column : cell.row;
        int &span = columns ? cell.columnSpan : cell.rowSpan;
        if (start > index)
            ++start;
        else if (start + span > index)
            ++span;
    }

    if (!candidate.validate(error))
        return false;
    *this = std::move(candidate);
    return true;
}

bool LayoutModel::insertRow(int index, std::string *error)
{
    return insertTrack(Orientation::Vertical, index, error);
}

bool LayoutModel::insertColumn(int index, std::string *error)
{
    return insertTrack(Orientation::Horizontal, index, error);
}

bool LayoutModel::addTrackAfter(Orientation orientation, int index, std::vector<int> *added,
                                std::string *error)
{
    const bool columns = orientation == Orientation::Horizontal;
    const std::vector<double> &weights = columns ? columnWeights_ : rowWeights_;
    if (index < 0 || index >= static_cast<int>(weights.size())) {
        setError(error, "Track index is out of range.");
        return false;
    }
    if (static_cast<int>(weights.size()) >= kMaxTracks) {
        setError(error, "The grid already has the maximum of " + std::to_string(kMaxTracks) + " tracks.");
        return false;
    }

    LayoutModel candidate = *this;
    std::vector<double> &target = columns ? candidate.columnWeights_ : candidate.rowWeights_;
    // Weights are relative: the new track is as big as track `index`, the
    // others shrink in proportion.
    target.insert(target.begin() + index + 1, target[static_cast<std::size_t>(index)]);

    std::vector<LayoutCell> fresh;
    for (auto &cell : candidate.cells_) {
        int &start = columns ? cell.column : cell.row;
        int &span = columns ? cell.columnSpan : cell.rowSpan;
        if (start > index) {
            ++start; // after the new track
        } else if (start + span - 1 > index) {
            ++span; // crosses the boundary: grows over the new track
        } else if (start + span - 1 == index) {
            LayoutCell next = cell; // ends on the track: a new cell beside it
            (columns ? next.column : next.row) = index + 1;
            (columns ? next.columnSpan : next.rowSpan) = 1;
            fresh.push_back(next);
        }
    }
    std::vector<int> ids;
    for (auto &cell : fresh) {
        cell.id = candidate.nextCellId();
        ids.push_back(cell.id);
        candidate.cells_.push_back(cell);
    }
    if (static_cast<int>(candidate.cells_.size()) > kMaxCells) {
        setError(error, "The grid already has the maximum number of cells.");
        return false;
    }
    if (!candidate.validate(error))
        return false;
    *this = std::move(candidate);
    if (added)
        *added = std::move(ids);
    return true;
}

bool LayoutModel::addRowAfter(int index, std::vector<int> *added, std::string *error)
{
    return addTrackAfter(Orientation::Vertical, index, added, error);
}

bool LayoutModel::addColumnAfter(int index, std::vector<int> *added, std::string *error)
{
    return addTrackAfter(Orientation::Horizontal, index, added, error);
}

bool LayoutModel::mergeCells(int firstId, int secondId, std::string *error)
{
    if (firstId == secondId) {
        setError(error, "Choose two different cells.");
        return false;
    }

    const int firstIndex = indexOfCell(firstId);
    const int secondIndex = indexOfCell(secondId);
    if (firstIndex < 0 || secondIndex < 0) {
        setError(error, "A selected cell does not exist.");
        return false;
    }

    const LayoutCell a = cells_[static_cast<std::size_t>(firstIndex)];
    const LayoutCell b = cells_[static_cast<std::size_t>(secondIndex)];
    Orientation orientation;
    if (!sameEdge(a, b, &orientation)) {
        setError(error, "Cells must share a complete edge to be merged.");
        return false;
    }

    LayoutCell merged;
    merged.id = std::min(a.id, b.id);
    merged.scramble = a.scramble.empty() ? b.scramble : a.scramble; // what was hidden stays hidden
    merged.row = std::min(a.row, b.row);
    merged.column = std::min(a.column, b.column);
    merged.rowSpan = orientation == Orientation::Vertical ? a.rowSpan + b.rowSpan : a.rowSpan;
    merged.columnSpan = orientation == Orientation::Horizontal
                            ? a.columnSpan + b.columnSpan : a.columnSpan;

    LayoutModel candidate = *this;
    candidate.cells_.erase(candidate.cells_.begin() + std::max(firstIndex, secondIndex));
    candidate.cells_.erase(candidate.cells_.begin() + std::min(firstIndex, secondIndex));
    candidate.cells_.push_back(merged);
    if (!candidate.validate(error))
        return false;
    *this = std::move(candidate);
    return true;
}

bool LayoutModel::splitCell(int cellId, Orientation orientation, std::string *error)
{
    if (indexOfCell(cellId) < 0) {
        setError(error, "Cell does not exist.");
        return false;
    }

    LayoutModel candidate = *this;
    {
        const LayoutCell &cell = candidate.cells_[static_cast<std::size_t>(candidate.indexOfCell(cellId))];
        const bool horizontal = orientation == Orientation::Horizontal;
        if ((horizontal ? cell.columnSpan : cell.rowSpan) < 2) {
            // Single-track cell: add a track through it first. That widens
            // this cell (and its neighbours on the same track) to span 2.
            const int track = horizontal ? cell.column : cell.row;
            if (!candidate.insertTrack(orientation, track, error))
                return false;
        }
    }

    const int index = candidate.indexOfCell(cellId);
    const LayoutCell original = candidate.cells_[static_cast<std::size_t>(index)];
    LayoutCell first = original;
    LayoutCell second = original;
    if (orientation == Orientation::Horizontal) {
        first.columnSpan = original.columnSpan / 2;
        second.column += first.columnSpan;
        second.columnSpan = original.columnSpan - first.columnSpan;
    } else {
        first.rowSpan = original.rowSpan / 2;
        second.row += first.rowSpan;
        second.rowSpan = original.rowSpan - first.rowSpan;
    }
    second.id = candidate.nextCellId();
    candidate.cells_[static_cast<std::size_t>(index)] = first;
    candidate.cells_.push_back(second);
    if (!candidate.validate(error))
        return false;
    *this = std::move(candidate);
    return true;
}

bool LayoutModel::validate(std::string *error) const
{
    const int rowCount = rows();
    const int columnCount = columns();
    if (rowCount < 1 || columnCount < 1 || rowCount > kMaxTracks || columnCount > kMaxTracks) {
        setError(error, "Grid dimensions are invalid.");
        return false;
    }
    for (double value : rowWeights_) {
        if (!validWeight(value)) {
            setError(error, "Row weights must be finite and at least " + formatWeight(kMinWeight) + ".");
            return false;
        }
    }
    for (double value : columnWeights_) {
        if (!validWeight(value)) {
            setError(error, "Column weights must be finite and at least " + formatWeight(kMinWeight) + ".");
            return false;
        }
    }
    if (cells_.empty() || cells_.size() > static_cast<std::size_t>(kMaxCells)) {
        setError(error, "Cell count is invalid.");
        return false;
    }

    std::set<int> ids;
    std::vector<int> occupancy(static_cast<std::size_t>(rowCount * columnCount), 0);
    for (const auto &cell : cells_) {
        // Bounds are checked without adding start + span, so huge values
        // from a profile file cannot overflow int.
        if (cell.id <= 0 || ids.count(cell.id) ||
            cell.row < 0 || cell.column < 0 ||
            cell.rowSpan < 1 || cell.columnSpan < 1 ||
            cell.row >= rowCount || cell.column >= columnCount ||
            cell.rowSpan > rowCount - cell.row ||
            cell.columnSpan > columnCount - cell.column) {
            setError(error, "A cell has an invalid ID or geometry.");
            return false;
        }
        ids.insert(cell.id);
        for (int row = cell.row; row < cell.row + cell.rowSpan; ++row) {
            for (int column = cell.column; column < cell.column + cell.columnSpan; ++column) {
                const int position = row * columnCount + column;
                if (++occupancy[static_cast<std::size_t>(position)] > 1) {
                    setError(error, "Cells overlap.");
                    return false;
                }
            }
        }
    }
    for (int count : occupancy) {
        if (count != 1) {
            setError(error, "Layout contains an uncovered grid area.");
            return false;
        }
    }
    return true;
}

const LayoutCell *LayoutModel::findCell(int cellId) const noexcept
{
    const int index = indexOfCell(cellId);
    return index < 0 ? nullptr : &cells_[static_cast<std::size_t>(index)];
}

namespace {
std::vector<int> trackEdges(const std::vector<double> &weights, int origin, int length)
{
    double total = 0.0;
    for (double w : weights)
        total += w;
    std::vector<int> edges(weights.size() + 1);
    double sum = 0.0;
    edges[0] = origin;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        sum += weights[i];
        edges[i + 1] = origin + static_cast<int>(std::lround(length * (sum / total)));
    }
    edges.back() = origin + length; // no rounding gap at the far edge
    return edges;
}
}

bool LayoutModel::setScramble(int cellId, const std::string &look, std::string *error)
{
    const int index = indexOfCell(cellId);
    if (index < 0) {
        setError(error, "No cell " + std::to_string(cellId) + ".");
        return false;
    }
    image::StoyStyle style{};
    if (look != "" && look != "off" && !image::parseStoyStyle(look, &style)) {
        setError(error, "Unknown scramble look '" + look + "': off or " + image::stoyLookList() + ".");
        return false;
    }
    cells_[static_cast<std::size_t>(index)].scramble = look == "off" ? std::string() : look;
    return true;
}

std::vector<Rect> LayoutModel::cellRects(const Rect &area) const
{
    const auto xs = trackEdges(columnWeights_, area.x, area.width);
    const auto ys = trackEdges(rowWeights_, area.y, area.height);
    std::vector<Rect> rects;
    rects.reserve(cells_.size());
    for (const auto &cell : cells_) {
        const auto c0 = static_cast<std::size_t>(cell.column);
        const auto r0 = static_cast<std::size_t>(cell.row);
        const auto c1 = c0 + static_cast<std::size_t>(cell.columnSpan);
        const auto r1 = r0 + static_cast<std::size_t>(cell.rowSpan);
        Rect r{xs[c0], ys[r0], xs[c1] - xs[c0], ys[r1] - ys[r0]};
        if (borders_) { // half the gap from each inner edge
            const int half = borderWidth() / 2;
            const int left = c0 > 0 ? half : 0, top = r0 > 0 ? half : 0;
            const int right = c1 < columnWeights_.size() ? borderWidth() - half : 0;
            const int bottom = r1 < rowWeights_.size() ? borderWidth() - half : 0;
            r = {r.x + left, r.y + top, std::max(1, r.width - left - right), std::max(1, r.height - top - bottom)};
        }
        rects.push_back(r);
    }
    return rects;
}

std::vector<int> LayoutModel::columnEdges(const Rect &area) const
{
    return trackEdges(columnWeights_, area.x, area.width);
}

std::vector<int> LayoutModel::rowEdges(const Rect &area) const
{
    return trackEdges(rowWeights_, area.y, area.height);
}

Rect LayoutModel::cellRect(int cellId, const Rect &area) const
{
    const int index = indexOfCell(cellId);
    if (index < 0)
        return {};
    return cellRects(area)[static_cast<std::size_t>(index)];
}

json::Value LayoutModel::toJsonValue() const
{
    json::Value root;
    root.set("version", json::Value::number(1));
    json::Value rows = json::Value::array();
    for (double weight : rowWeights_) rows.push(json::Value::number(weight));
    root.set("rowWeights", rows);
    json::Value columns = json::Value::array();
    for (double weight : columnWeights_) columns.push(json::Value::number(weight));
    root.set("columnWeights", columns);
    json::Value cells = json::Value::array();
    for (const auto &cell : cells_) {
        json::Value item;
        item.set("id", json::Value::number(cell.id));
        item.set("row", json::Value::number(cell.row));
        item.set("column", json::Value::number(cell.column));
        item.set("rowSpan", json::Value::number(cell.rowSpan));
        item.set("columnSpan", json::Value::number(cell.columnSpan));
        if (!cell.scramble.empty())
            item.set("scramble", json::Value::string(cell.scramble));
        cells.push(item);
    }
    root.set("cells", cells);
    if (borders_)
        root.set("borders", json::Value::boolean(true));
    if (adaptation_ != Adaptation::Adaptive) // the default: not written
        root.set("wall", json::Value::string(adaptationName(adaptation_)));
    return root;
}

std::string LayoutModel::toJson() const
{
    return json::serialize(toJsonValue());
}

bool LayoutModel::fromJsonValue(const json::Value &root, LayoutModel *out, std::string *error)
{
    if (!out) {
        setError(error, "Output model pointer is null.");
        return false;
    }
    int version = 0;
    if (!root.isObject() || !json::readInt(root.find("version"), &version) || version != 1) {
        setError(error, "Unsupported layout profile version.");
        return false;
    }
    const json::Value *rows = root.find("rowWeights");
    const json::Value *columns = root.find("columnWeights");
    const json::Value *cells = root.find("cells");
    if (!rows || !columns || !cells || !rows->isArray() || !columns->isArray() ||
        !cells->isArray() || rows->asArray().empty() || columns->asArray().empty() ||
        rows->asArray().size() > static_cast<std::size_t>(kMaxTracks) ||
        columns->asArray().size() > static_cast<std::size_t>(kMaxTracks) ||
        cells->asArray().empty() || cells->asArray().size() > static_cast<std::size_t>(kMaxCells)) {
        setError(error, "Profile dimensions or cell count are invalid.");
        return false;
    }

    const json::Value *borders = root.find("borders");
    if (borders && !borders->isBool()) {
        setError(error, "'borders' must be true or false.");
        return false;
    }
    LayoutModel candidate;
    candidate.rowWeights_.clear();
    candidate.borders_ = borders && borders->asBool();
    if (const json::Value *wall = root.find("wall");
        wall && !(wall->isString() && parseAdaptation(wall->asString(), &candidate.adaptation_))) {
        setError(error, "'wall' must be \"brick\", \"adaptive\" or \"shapeshifter\".");
        return false;
    }
    candidate.columnWeights_.clear();
    candidate.cells_.clear();
    for (const auto &value : rows->asArray()) {
        if (!value.isNumber()) {
            setError(error, "Row weight is not numeric.");
            return false;
        }
        candidate.rowWeights_.push_back(value.asNumber());
    }
    for (const auto &value : columns->asArray()) {
        if (!value.isNumber()) {
            setError(error, "Column weight is not numeric.");
            return false;
        }
        candidate.columnWeights_.push_back(value.asNumber());
    }
    static const char *const required[] = {"id", "row", "column", "rowSpan", "columnSpan"};
    for (const auto &item : cells->asArray()) {
        if (!item.isObject()) {
            setError(error, "Cell entry is not an object.");
            return false;
        }
        int fields[5] = {};
        for (int i = 0; i < 5; ++i) {
            if (!json::readInt(item.find(required[i]), &fields[i])) {
                setError(error, std::string("Cell field '") + required[i] +
                                    "' is missing or not an integer.");
                return false;
            }
        }
        LayoutCell parsed{fields[0], fields[1], fields[2], fields[3], fields[4], {}};
        if (const json::Value *look = item.find("scramble")) {
            image::StoyStyle style{};
            if (look->isBool()) { // older profiles: true = scrambled (with TV static)
                parsed.scramble = look->asBool() ? "static" : "";
            } else if (look->isString() && image::parseStoyStyle(look->asString(), &style)) {
                parsed.scramble = look->asString();
            } else {
                setError(error, "Cell field 'scramble' must be static, v1, v2, v3 or v4.");
                return false;
            }
        }
        candidate.cells_.push_back(std::move(parsed));
    }

    if (!candidate.validate(error))
        return false;
    *out = std::move(candidate);
    return true;
}

bool LayoutModel::fromJson(const std::string &text, LayoutModel *out, std::string *error)
{
    json::Value root;
    if (!json::parse(text, &root, error))
        return false;
    return fromJsonValue(root, out, error);
}

} // namespace ww
