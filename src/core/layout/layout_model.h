#pragma once

#include <QString>
#include <Qt>
#include <QVector>

struct LayoutCell
{
    int id = 0;
    int row = 0;
    int column = 0;
    int rowSpan = 1;
    int columnSpan = 1;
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
    const QVector<double> &rowWeights() const noexcept { return rowWeights_; }
    const QVector<double> &columnWeights() const noexcept { return columnWeights_; }
    const QVector<LayoutCell> &cells() const noexcept { return cells_; }

    // Replaces the grid with rows x columns single cells. Existing merges are
    // discarded; use insertRow()/insertColumn() to grow while keeping them.
    bool setDimensions(int rows, int columns, QString *error = nullptr);
    // Splits track `index` into two equal halves. Cells crossing the track
    // grow by one span, so the on-screen geometry is unchanged.
    bool insertRow(int index, QString *error = nullptr);
    bool insertColumn(int index, QString *error = nullptr);
    bool setRowWeights(const QVector<double> &weights, QString *error = nullptr);
    bool setColumnWeights(const QVector<double> &weights, QString *error = nullptr);
    bool resizeColumnDivider(int divider, double firstWeight, double secondWeight,
                             QString *error = nullptr);
    bool resizeRowDivider(int divider, double firstWeight, double secondWeight,
                          QString *error = nullptr);

    // All editing operations are transactional: on failure the model is
    // left unchanged.
    bool mergeCells(int firstId, int secondId, QString *error = nullptr);
    // Splits a cell in two. Qt::Horizontal gives two side-by-side cells,
    // Qt::Vertical gives two stacked cells. A cell that spans a single track
    // in that direction gets a new track inserted for it.
    bool splitCell(int cellId, Qt::Orientation orientation, QString *error = nullptr);

    bool validate(QString *error = nullptr) const;
    QString toJson() const;
    static bool fromJson(const QString &json, LayoutModel *out, QString *error = nullptr);

private:
    int nextCellId() const noexcept;
    int indexOfCell(int cellId) const noexcept;
    bool replaceWeights(QVector<double> *target, const QVector<double> &weights,
                        const char *axis, QString *error);
    bool resizeDivider(QVector<double> *weights, int divider, double firstWeight,
                       double secondWeight, const char *axis, QString *error);
    bool insertTrack(Qt::Orientation orientation, int index, QString *error);
    static void setError(QString *error, const QString &message);

    QVector<double> rowWeights_;
    QVector<double> columnWeights_;
    QVector<LayoutCell> cells_;
};
