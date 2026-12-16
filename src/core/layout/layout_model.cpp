#include "layout_model.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr int kMaxTracks = 64;
constexpr int kMaxCells = 4096;
constexpr double kMinWeight = 0.0001;
constexpr double kWeightEpsilon = 1e-8;

bool positiveFinite(double value)
{
    return std::isfinite(value) && value > 0.0;
}

bool sameEdge(const LayoutCell &a, const LayoutCell &b, Qt::Orientation *orientation)
{
    if (a.row == b.row && a.rowSpan == b.rowSpan) {
        if (a.column + a.columnSpan == b.column ||
            b.column + b.columnSpan == a.column) {
            *orientation = Qt::Horizontal;
            return true;
        }
    }
    if (a.column == b.column && a.columnSpan == b.columnSpan) {
        if (a.row + a.rowSpan == b.row ||
            b.row + b.rowSpan == a.row) {
            *orientation = Qt::Vertical;
            return true;
        }
    }
    return false;
}
}

LayoutModel::LayoutModel(int rowCount, int columnCount)
{
    setDimensions(rowCount, columnCount);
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

void LayoutModel::setError(QString *error, const QString &message) const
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
        if (!positiveFinite(weight)) {
            setError(error, QStringLiteral("%1 weights must be finite and greater than zero.")
                                .arg(QString::fromLatin1(axis)));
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

bool LayoutModel::resizeColumnDivider(int divider, double firstWeight, double secondWeight,
                                      QString *error)
{
    if (divider < 0 || divider + 1 >= columnWeights_.size() ||
        !positiveFinite(firstWeight) || !positiveFinite(secondWeight)) {
        setError(error, QStringLiteral("Invalid column divider or track weights."));
        return false;
    }
    const double total = columnWeights_[divider] + columnWeights_[divider + 1];
    if (!positiveFinite(total) || firstWeight + secondWeight <= kMinWeight) {
        setError(error, QStringLiteral("Divider resize would create an invalid track."));
        return false;
    }
    const double requested = firstWeight + secondWeight;
    columnWeights_[divider] = total * firstWeight / requested;
    columnWeights_[divider + 1] = total * secondWeight / requested;
    return true;
}

bool LayoutModel::resizeRowDivider(int divider, double firstWeight, double secondWeight,
                                   QString *error)
{
    if (divider < 0 || divider + 1 >= rowWeights_.size() ||
        !positiveFinite(firstWeight) || !positiveFinite(secondWeight)) {
        setError(error, QStringLiteral("Invalid row divider or track weights."));
        return false;
    }
    const double total = rowWeights_[divider] + rowWeights_[divider + 1];
    if (!positiveFinite(total) || firstWeight + secondWeight <= kMinWeight) {
        setError(error, QStringLiteral("Divider resize would create an invalid track."));
        return false;
    }
    const double requested = firstWeight + secondWeight;
    rowWeights_[divider] = total * firstWeight / requested;
    rowWeights_[divider + 1] = total * secondWeight / requested;
    return true;
}

int LayoutModel::nextCellId() const noexcept
{
    int id = 1;
    for (const auto &cell : cells_)
        id = std::max(id, cell.id + 1);
    return id;
}

bool LayoutModel::mergeCells(int firstId, int secondId, QString *error)
{
    if (firstId == secondId) {
        setError(error, QStringLiteral("Choose two different cells."));
        return false;
    }

    int firstIndex = -1;
    int secondIndex = -1;
    for (int i = 0; i < cells_.size(); ++i) {
        if (cells_[i].id == firstId) firstIndex = i;
        if (cells_[i].id == secondId) secondIndex = i;
    }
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

    const int high = std::max(firstIndex, secondIndex);
    const int low = std::min(firstIndex, secondIndex);
    cells_.removeAt(high);
    cells_.removeAt(low);
    cells_.push_back(merged);
    return validate(error);
}

bool LayoutModel::splitCell(int cellId, Qt::Orientation orientation, QString *error)
{
    int index = -1;
    for (int i = 0; i < cells_.size(); ++i) {
        if (cells_[i].id == cellId) { index = i; break; }
    }
    if (index < 0) {
        setError(error, QStringLiteral("Cell does not exist."));
        return false;
    }

    const LayoutCell original = cells_[index];
    const int span = orientation == Qt::Horizontal ? original.columnSpan : original.rowSpan;
    if (span < 2) {
        setError(error, QStringLiteral("Cell cannot be split in that direction."));
        return false;
    }

    LayoutCell first = original;
    LayoutCell second = original;
    if (orientation == Qt::Horizontal) {
        first.columnSpan = span / 2;
        second.column += first.columnSpan;
        second.columnSpan = span - first.columnSpan;
    } else {
        first.rowSpan = span / 2;
        second.row += first.rowSpan;
        second.rowSpan = span - first.rowSpan;
    }
    second.id = nextCellId();
    cells_[index] = first;
    cells_.push_back(second);
    return validate(error);
}

bool LayoutModel::validate(QString *error) const
{
    if (rowWeights_.isEmpty() || columnWeights_.isEmpty() ||
        rowWeights_.size() > kMaxTracks || columnWeights_.size() > kMaxTracks) {
        setError(error, QStringLiteral("Grid dimensions are invalid."));
        return false;
    }
    for (double value : rowWeights_) {
        if (!positiveFinite(value)) {
            setError(error, QStringLiteral("Row weights must be finite and positive."));
            return false;
        }
    }
    for (double value : columnWeights_) {
        if (!positiveFinite(value)) {
            setError(error, QStringLiteral("Column weights must be finite and positive."));
            return false;
        }
    }
    if (cells_.isEmpty() || cells_.size() > kMaxCells) {
        setError(error, QStringLiteral("Cell count is invalid."));
        return false;
    }

    QSet<int> ids;
    QVector<int> occupancy(rowWeights_.size() * columnWeights_.size(), 0);
    for (const auto &cell : cells_) {
        if (cell.id <= 0 || ids.contains(cell.id) ||
            cell.row < 0 || cell.column < 0 ||
            cell.rowSpan < 1 || cell.columnSpan < 1 ||
            cell.row + cell.rowSpan > rowWeights_.size() ||
            cell.column + cell.columnSpan > columnWeights_.size()) {
            setError(error, QStringLiteral("A cell has an invalid ID or geometry."));
            return false;
        }
        ids.insert(cell.id);
        for (int row = cell.row; row < cell.row + cell.rowSpan; ++row) {
            for (int column = cell.column; column < cell.column + cell.columnSpan; ++column) {
                const int position = row * columnWeights_.size() + column;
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

    QJsonArray rows;
    for (double weight : rowWeights_) rows.append(weight);
    root.insert(QStringLiteral("rowWeights"), rows);

    QJsonArray columns;
    for (double weight : columnWeights_) columns.append(weight);
    root.insert(QStringLiteral("columnWeights"), columns);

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
        if (error) *error = QStringLiteral("Output model pointer is null.");
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Invalid JSON: %1").arg(parseError.errorString());
        return false;
    }

    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("version")).toInt(-1) != 1) {
        if (error) *error = QStringLiteral("Unsupported layout profile version.");
        return false;
    }

    const QJsonArray rows = root.value(QStringLiteral("rowWeights")).toArray();
    const QJsonArray columns = root.value(QStringLiteral("columnWeights")).toArray();
    const QJsonArray cells = root.value(QStringLiteral("cells")).toArray();
    if (rows.isEmpty() || columns.isEmpty() || rows.size() > kMaxTracks ||
        columns.size() > kMaxTracks || cells.isEmpty() || cells.size() > kMaxCells) {
        if (error) *error = QStringLiteral("Profile dimensions or cell count are invalid.");
        return false;
    }

    LayoutModel candidate;
    for (const auto &value : rows) {
        if (!value.isDouble()) {
            if (error) *error = QStringLiteral("Row weight is not numeric.");
            return false;
        }
        candidate.rowWeights_.push_back(value.toDouble());
    }
    for (const auto &value : columns) {
        if (!value.isDouble()) {
            if (error) *error = QStringLiteral("Column weight is not numeric.");
            return false;
        }
        candidate.columnWeights_.push_back(value.toDouble());
    }
    for (const auto &value : cells) {
        if (!value.isObject()) {
            if (error) *error = QStringLiteral("Cell entry is not an object.");
            return false;
        }
        const QJsonObject item = value.toObject();
        const QStringList required = {QStringLiteral("id"), QStringLiteral("row"),
            QStringLiteral("column"), QStringLiteral("rowSpan"), QStringLiteral("columnSpan")};
        for (const auto &key : required) {
            if (!item.value(key).isDouble()) {
                if (error) *error = QStringLiteral("Cell field '%1' is missing or invalid.").arg(key);
                return false;
            }
        }
        candidate.cells_.push_back({
            item.value(QStringLiteral("id")).toInt(),
            item.value(QStringLiteral("row")).toInt(),
            item.value(QStringLiteral("column")).toInt(),
            item.value(QStringLiteral("rowSpan")).toInt(),
            item.value(QStringLiteral("columnSpan")).toInt()
        });
    }

    if (!candidate.validate(error))
        return false;
    *out = candidate;
    return true;
}
