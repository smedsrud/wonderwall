#include "layout_model.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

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

// Reads a JSON value as an exact int. Rejects fractions, non-numbers and
// values outside the int range instead of silently converting them.
bool readExactInt(const QJsonValue &value, int *out)
{
    if (!value.isDouble())
        return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::trunc(number) != number ||
        number < static_cast<double>(std::numeric_limits<int>::min()) ||
        number > static_cast<double>(std::numeric_limits<int>::max())) {
        return false;
    }
    *out = static_cast<int>(number);
    return true;
}

bool sameEdge(const LayoutCell &a, const LayoutCell &b, Qt::Orientation *orientation)
{
    if (a.row == b.row && a.rowSpan == b.rowSpan &&
        (a.column + a.columnSpan == b.column || b.column + b.columnSpan == a.column)) {
        *orientation = Qt::Horizontal;
        return true;
    }
    if (a.column == b.column && a.columnSpan == b.columnSpan &&
        (a.row + a.rowSpan == b.row || b.row + b.rowSpan == a.row)) {
        *orientation = Qt::Vertical;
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
        {1, 0, 0, 2, 1},
        {2, 0, 1, 1, 1},
        {3, 1, 1, 1, 1}
    };
    return model;
}

void LayoutModel::setError(QString *error, const QString &message)
{
    if (error)
        *error = message;
}

bool LayoutModel::setDimensions(int rowCount, int columnCount, QString *error)
{
    if (rowCount < 1 || rowCount > kMaxTracks ||
        columnCount < 1 || columnCount > kMaxTracks) {
        setError(error, QStringLiteral("Rows and columns must be between 1 and %1.").arg(kMaxTracks));
        return false;
    }

    QVector<double> newRows(rowCount, 1.0);
    QVector<double> newColumns(columnCount, 1.0);
    QVector<LayoutCell> newCells;
    newCells.reserve(rowCount * columnCount);
    int id = 1;
    for (int row = 0; row < rowCount; ++row) {
        for (int column = 0; column < columnCount; ++column)
            newCells.push_back({id++, row, column, 1, 1});
    }

    rowWeights_ = std::move(newRows);
    columnWeights_ = std::move(newColumns);
    cells_ = std::move(newCells);
    return true;
}

bool LayoutModel::replaceWeights(QVector<double> *target, const QVector<double> &weights,
                                 const char *axis, QString *error)
{
    if (weights.size() != target->size()) {
        setError(error, QStringLiteral("%1 weight count does not match the grid.")
                            .arg(QString::fromLatin1(axis)));
        return false;
    }
    for (double weight : weights) {
        if (!validWeight(weight)) {
            setError(error, QStringLiteral("%1 weights must be finite and at least %2.")
                                .arg(QString::fromLatin1(axis)).arg(kMinWeight));
            return false;
        }
    }
    *target = weights;
    return true;
}

bool LayoutModel::setRowWeights(const QVector<double> &weights, QString *error)
{
    return replaceWeights(&rowWeights_, weights, "Row", error);
}

bool LayoutModel::setColumnWeights(const QVector<double> &weights, QString *error)
{
    return replaceWeights(&columnWeights_, weights, "Column", error);
}

bool LayoutModel::resizeDivider(QVector<double> *weights, int divider, double firstWeight,
                                double secondWeight, const char *axis, QString *error)
{
    if (divider < 0 || divider + 1 >= weights->size() ||
        !positiveFinite(firstWeight) || !positiveFinite(secondWeight)) {
        setError(error, QStringLiteral("Invalid %1 divider or track weights.")
                            .arg(QString::fromLatin1(axis)));
        return false;
    }
    const double total = (*weights)[divider] + (*weights)[divider + 1];
    const double requested = firstWeight + secondWeight;
    if (!positiveFinite(total) || !positiveFinite(requested)) {
        setError(error, QStringLiteral("Divider resize would create an invalid track."));
        return false;
    }
    // Keep both tracks at least kMinWeight so a divider can never be dragged
    // far enough to make a track effectively invisible.
    if (total < 2.0 * kMinWeight) {
        setError(error, QStringLiteral("Tracks are too small to resize."));
        return false;
    }
    const double first = std::clamp(total * firstWeight / requested, kMinWeight, total - kMinWeight);
    // total - first can round to just below kMinWeight; clamp it as well.
    // The combined weight may then drift by one ulp, which is harmless.
    (*weights)[divider] = first;
    (*weights)[divider + 1] = std::max(total - first, kMinWeight);
    return true;
}

bool LayoutModel::resizeColumnDivider(int divider, double firstWeight, double secondWeight,
                                      QString *error)
{
    return resizeDivider(&columnWeights_, divider, firstWeight, secondWeight, "column", error);
}

bool LayoutModel::resizeRowDivider(int divider, double firstWeight, double secondWeight,
                                   QString *error)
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
    for (int i = 0; i < cells_.size(); ++i) {
        if (cells_[i].id == cellId)
            return i;
    }
    return -1;
}

bool LayoutModel::insertTrack(Qt::Orientation orientation, int index, QString *error)
{
    const bool columns = orientation == Qt::Horizontal;
    QVector<double> &weights = columns ? columnWeights_ : rowWeights_;
    if (index < 0 || index >= weights.size()) {
        setError(error, QStringLiteral("Track index is out of range."));
        return false;
    }
    if (weights.size() >= kMaxTracks) {
        setError(error, QStringLiteral("The grid already has the maximum of %1 tracks.")
                            .arg(kMaxTracks));
        return false;
    }
    if (weights[index] < 2.0 * kMinWeight) {
        setError(error, QStringLiteral("Track is too small to split."));
        return false;
    }

    LayoutModel candidate = *this;
    QVector<double> &targetWeights = columns ? candidate.columnWeights_ : candidate.rowWeights_;
    const double half = targetWeights[index] / 2.0;
    targetWeights[index] = half;
    targetWeights.insert(index + 1, half);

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

bool LayoutModel::insertRow(int index, QString *error)
{
    return insertTrack(Qt::Vertical, index, error);
}

bool LayoutModel::insertColumn(int index, QString *error)
{
    return insertTrack(Qt::Horizontal, index, error);
}

bool LayoutModel::mergeCells(int firstId, int secondId, QString *error)
{
    if (firstId == secondId) {
        setError(error, QStringLiteral("Choose two different cells."));
        return false;
    }

    const int firstIndex = indexOfCell(firstId);
    const int secondIndex = indexOfCell(secondId);
    if (firstIndex < 0 || secondIndex < 0) {
        setError(error, QStringLiteral("A selected cell does not exist."));
        return false;
    }

    const LayoutCell a = cells_[firstIndex];
    const LayoutCell b = cells_[secondIndex];
    Qt::Orientation orientation;
    if (!sameEdge(a, b, &orientation)) {
        setError(error, QStringLiteral("Cells must share a complete edge to be merged."));
        return false;
    }

    LayoutCell merged;
    merged.id = std::min(a.id, b.id);
    merged.row = std::min(a.row, b.row);
    merged.column = std::min(a.column, b.column);
    merged.rowSpan = orientation == Qt::Vertical ? a.rowSpan + b.rowSpan : a.rowSpan;
    merged.columnSpan = orientation == Qt::Horizontal
                            ? a.columnSpan + b.columnSpan : a.columnSpan;

    LayoutModel candidate = *this;
    candidate.cells_.removeAt(std::max(firstIndex, secondIndex));
    candidate.cells_.removeAt(std::min(firstIndex, secondIndex));
    candidate.cells_.push_back(merged);
    if (!candidate.validate(error))
        return false;
    *this = std::move(candidate);
    return true;
}

bool LayoutModel::splitCell(int cellId, Qt::Orientation orientation, QString *error)
{
    if (indexOfCell(cellId) < 0) {
        setError(error, QStringLiteral("Cell does not exist."));
        return false;
    }

    LayoutModel candidate = *this;
    {
        const LayoutCell &cell = candidate.cells_[candidate.indexOfCell(cellId)];
        const bool horizontal = orientation == Qt::Horizontal;
        if ((horizontal ? cell.columnSpan : cell.rowSpan) < 2) {
            // Single-track cell: add a track through it first. That widens
            // this cell (and its neighbours on the same track) to span 2.
            const int track = horizontal ? cell.column : cell.row;
            if (!candidate.insertTrack(orientation, track, error))
                return false;
        }
    }

    const int index = candidate.indexOfCell(cellId);
    const LayoutCell original = candidate.cells_[index];
    LayoutCell first = original;
    LayoutCell second = original;
    if (orientation == Qt::Horizontal) {
        first.columnSpan = original.columnSpan / 2;
        second.column += first.columnSpan;
        second.columnSpan = original.columnSpan - first.columnSpan;
    } else {
        first.rowSpan = original.rowSpan / 2;
        second.row += first.rowSpan;
        second.rowSpan = original.rowSpan - first.rowSpan;
    }
    second.id = candidate.nextCellId();
    candidate.cells_[index] = first;
    candidate.cells_.push_back(second);
    if (!candidate.validate(error))
        return false;
    *this = std::move(candidate);
    return true;
}

bool LayoutModel::validate(QString *error) const
{
    const int rowCount = rows();
    const int columnCount = columns();
    if (rowCount < 1 || columnCount < 1 || rowCount > kMaxTracks || columnCount > kMaxTracks) {
        setError(error, QStringLiteral("Grid dimensions are invalid."));
        return false;
    }
    for (double value : rowWeights_) {
        if (!validWeight(value)) {
            setError(error, QStringLiteral("Row weights must be finite and at least %1.").arg(kMinWeight));
            return false;
        }
    }
    for (double value : columnWeights_) {
        if (!validWeight(value)) {
            setError(error, QStringLiteral("Column weights must be finite and at least %1.").arg(kMinWeight));
            return false;
        }
    }
    if (cells_.isEmpty() || cells_.size() > kMaxCells) {
        setError(error, QStringLiteral("Cell count is invalid."));
        return false;
    }

    QSet<int> ids;
    QVector<int> occupancy(rowCount * columnCount, 0);
    for (const auto &cell : cells_) {
        // Bounds are checked without adding start + span, so huge values
        // from a profile file cannot overflow int.
        if (cell.id <= 0 || ids.contains(cell.id) ||
            cell.row < 0 || cell.column < 0 ||
            cell.rowSpan < 1 || cell.columnSpan < 1 ||
            cell.row >= rowCount || cell.column >= columnCount ||
            cell.rowSpan > rowCount - cell.row ||
            cell.columnSpan > columnCount - cell.column) {
            setError(error, QStringLiteral("A cell has an invalid ID or geometry."));
            return false;
        }
        ids.insert(cell.id);
        for (int row = cell.row; row < cell.row + cell.rowSpan; ++row) {
            for (int column = cell.column; column < cell.column + cell.columnSpan; ++column) {
                const int position = row * columnCount + column;
                if (++occupancy[position] > 1) {
                    setError(error, QStringLiteral("Cells overlap."));
                    return false;
                }
            }
        }
    }
    for (int count : occupancy) {
        if (count != 1) {
            setError(error, QStringLiteral("Layout contains an uncovered grid area."));
            return false;
        }
    }
    return true;
}

QString LayoutModel::toJson() const
{
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);

    QJsonArray rowArray;
    for (double weight : rowWeights_) rowArray.append(weight);
    root.insert(QStringLiteral("rowWeights"), rowArray);

    QJsonArray columnArray;
    for (double weight : columnWeights_) columnArray.append(weight);
    root.insert(QStringLiteral("columnWeights"), columnArray);

    QJsonArray cells;
    for (const auto &cell : cells_) {
        QJsonObject item;
        item.insert(QStringLiteral("id"), cell.id);
        item.insert(QStringLiteral("row"), cell.row);
        item.insert(QStringLiteral("column"), cell.column);
        item.insert(QStringLiteral("rowSpan"), cell.rowSpan);
        item.insert(QStringLiteral("columnSpan"), cell.columnSpan);
        cells.append(item);
    }
    root.insert(QStringLiteral("cells"), cells);
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

bool LayoutModel::fromJson(const QString &json, LayoutModel *out, QString *error)
{
    if (!out) {
        setError(error, QStringLiteral("Output model pointer is null."));
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        setError(error, QStringLiteral("Invalid JSON: %1").arg(parseError.errorString()));
        return false;
    }

    const QJsonObject root = document.object();
    int version = 0;
    if (!readExactInt(root.value(QStringLiteral("version")), &version) || version != 1) {
        setError(error, QStringLiteral("Unsupported layout profile version."));
        return false;
    }

    const QJsonArray rowArray = root.value(QStringLiteral("rowWeights")).toArray();
    const QJsonArray columnArray = root.value(QStringLiteral("columnWeights")).toArray();
    const QJsonArray cells = root.value(QStringLiteral("cells")).toArray();
    if (rowArray.isEmpty() || columnArray.isEmpty() || rowArray.size() > kMaxTracks ||
        columnArray.size() > kMaxTracks || cells.isEmpty() || cells.size() > kMaxCells) {
        setError(error, QStringLiteral("Profile dimensions or cell count are invalid."));
        return false;
    }

    LayoutModel candidate;
    candidate.rowWeights_.clear();
    candidate.columnWeights_.clear();
    candidate.cells_.clear();
    for (const auto &value : rowArray) {
        if (!value.isDouble()) {
            setError(error, QStringLiteral("Row weight is not numeric."));
            return false;
        }
        candidate.rowWeights_.push_back(value.toDouble());
    }
    for (const auto &value : columnArray) {
        if (!value.isDouble()) {
            setError(error, QStringLiteral("Column weight is not numeric."));
            return false;
        }
        candidate.columnWeights_.push_back(value.toDouble());
    }
    const QStringList required = {QStringLiteral("id"), QStringLiteral("row"),
        QStringLiteral("column"), QStringLiteral("rowSpan"), QStringLiteral("columnSpan")};
    for (const auto &value : cells) {
        if (!value.isObject()) {
            setError(error, QStringLiteral("Cell entry is not an object."));
            return false;
        }
        const QJsonObject item = value.toObject();
        int fields[5] = {};
        for (int i = 0; i < required.size(); ++i) {
            if (!readExactInt(item.value(required[i]), &fields[i])) {
                setError(error, QStringLiteral("Cell field '%1' is missing or not an integer.")
                                    .arg(required[i]));
                return false;
            }
        }
        candidate.cells_.push_back({fields[0], fields[1], fields[2], fields[3], fields[4]});
    }

    if (!candidate.validate(error))
        return false;
    *out = std::move(candidate);
    return true;
}
