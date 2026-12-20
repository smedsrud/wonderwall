#pragma once

// Platform-independent grid model. Standard library only.

#include <string>
#include <vector>

namespace ww {

namespace json { class Value; }

// Horizontal: side by side (column direction). Vertical: stacked (rows).
enum class Orientation { Horizontal, Vertical };

// How much the wall changes its own grid to fit what the cells show:
//  - Brick: not at all; the lines stay where they were put.
//  - Adaptive (the default): for videos, and for applets that want one
//    shape (app.json size.aspect, one value); cells without a wish keep
//    three quarters of their size.
//  - ShapeShifter: for every wish, ranges too; cells without a wish keep half.
enum class Adaptation { Brick, Adaptive, ShapeShifter };
const char *adaptationName(Adaptation a) noexcept;  // "brick", "adaptive", "shapeshifter" (in the profile)
const char *adaptationLabel(Adaptation a) noexcept; // "Brick Wall", "Adaptive Wall", "Shape Shifter"
bool parseAdaptation(const std::string &name, Adaptation *out) noexcept;

struct Rect
{
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool operator==(const Rect &) const = default;
};

struct LayoutCell
{
    int id = 0;
    int row = 0;
    int column = 0;
    int rowSpan = 1;
    int columnSpan = 1;
    std::string scramble; // "" or a scramble look ("static", "v1" .. "v4"): the cell is always covered with it
};

class LayoutModel
{
public:
    // A default-constructed model is a valid 1x1 grid with one cell.
    LayoutModel();
    // Dimensions are clamped to [1, maxTracks()]. Use setDimensions() when
    // invalid input must be reported instead of corrected.
    LayoutModel(int rows, int columns);

    static constexpr int maxTracks() noexcept { return 64; }
    static constexpr int maxCells() noexcept { return 4096; }
    static constexpr double minWeight() noexcept { return 0.0001; }

    static LayoutModel standardThreeCell();

    int rows() const noexcept { return static_cast<int>(rowWeights_.size()); }
    int columns() const noexcept { return static_cast<int>(columnWeights_.size()); }
    const std::vector<double> &rowWeights() const noexcept { return rowWeights_; }
    const std::vector<double> &columnWeights() const noexcept { return columnWeights_; }
    const std::vector<LayoutCell> &cells() const noexcept { return cells_; }

    // Replaces the grid with rows x columns single cells. Existing merges are
    // discarded; use insertRow()/insertColumn() to grow while keeping them.
    bool setDimensions(int rows, int columns, std::string *error = nullptr);
    // Splits track `index` into two equal halves. Cells crossing the track
    // grow by one span, so the on-screen geometry is unchanged.
    bool insertRow(int index, std::string *error = nullptr);
    bool insertColumn(int index, std::string *error = nullptr);
    // Adds a new row after row `index` (Admin View's "+ Row"): every cell
    // that ends on that row gets a new empty cell below it, with the same
    // columns; cells that cross the boundary grow into the new row. The new
    // row is as tall as row `index`. New cell IDs go to `added` (optional).
    bool addRowAfter(int index, std::vector<int> *added = nullptr, std::string *error = nullptr);
    // The same for columns ("+ Column"): new cells to the right.
    bool addColumnAfter(int index, std::vector<int> *added = nullptr, std::string *error = nullptr);
    bool setRowWeights(const std::vector<double> &weights, std::string *error = nullptr);
    bool setColumnWeights(const std::vector<double> &weights, std::string *error = nullptr);
    bool resizeColumnDivider(int divider, double firstWeight, double secondWeight,
                             std::string *error = nullptr);
    bool resizeRowDivider(int divider, double firstWeight, double secondWeight,
                          std::string *error = nullptr);

    // All editing operations are transactional: on failure the model is
    // left unchanged.
    bool mergeCells(int firstId, int secondId, std::string *error = nullptr);
    // Splits a cell in two. Qt::Horizontal gives two side-by-side cells,
    // Qt::Vertical gives two stacked cells. A cell that spans a single track
    // in that direction gets a new track inserted for it.
    bool splitCell(int cellId, Orientation orientation, std::string *error = nullptr);

    bool validate(std::string *error = nullptr) const;
    const LayoutCell *findCell(int cellId) const noexcept;

    // Pixel rectangles of all cells inside `area`, in cells() order. Track
    // edges are computed once, so neighbouring cells share exact edges and
    // the cells cover the area with no gaps or overlaps.
    // With borders on, cells keep a gap of borderWidth() pixels between them
    // (not at the outer edge), where the wall shows a thin line.
    std::vector<Rect> cellRects(const Rect &area) const;
    Rect cellRect(int cellId, const Rect &area) const;
    // Pixel positions of the track edges (columns + 1 / rows + 1 values).
    std::vector<int> columnEdges(const Rect &area) const;
    std::vector<int> rowEdges(const Rect &area) const;

    bool borders() const noexcept { return borders_; }
    // A cell scrambled on its own, always, with this look ("static", "v1" ..
    // "v4"); "" or "off": not scrambled. The rest of the screen stays visible.
    bool setScramble(int cellId, const std::string &look, std::string *error = nullptr);
    void setBorders(bool on) noexcept { borders_ = on; }
    Adaptation adaptation() const noexcept { return adaptation_; }
    void setAdaptation(Adaptation a) noexcept { adaptation_ = a; }
    static constexpr int borderWidth() noexcept { return 4; }

    std::string toJson() const;
    json::Value toJsonValue() const;
    static bool fromJson(const std::string &text, LayoutModel *out, std::string *error = nullptr);
    static bool fromJsonValue(const json::Value &root, LayoutModel *out,
                              std::string *error = nullptr);

private:
    int nextCellId() const noexcept;
    int indexOfCell(int cellId) const noexcept;
    bool replaceWeights(std::vector<double> *target, const std::vector<double> &weights,
                        const char *axis, std::string *error);
    bool resizeDivider(std::vector<double> *weights, int divider, double firstWeight,
                       double secondWeight, const char *axis, std::string *error);
    bool insertTrack(Orientation orientation, int index, std::string *error);
    bool addTrackAfter(Orientation orientation, int index, std::vector<int> *added, std::string *error);
    static void setError(std::string *error, const std::string &message);

    bool borders_ = false;
    Adaptation adaptation_ = Adaptation::Adaptive;
    std::vector<double> rowWeights_;
    std::vector<double> columnWeights_;
    std::vector<LayoutCell> cells_;
};

} // namespace ww
