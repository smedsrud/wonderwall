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
    LayoutModel() = default;
    LayoutModel(int rows, int columns);

    static LayoutModel standardThreeCell();

    int rows() const noexcept { return rowWeights_.size(); }
    int columns() const noexcept { return columnWeights_.size(); }
    const QVector<double> &rowWeights() const noexcept { return rowWeights_; }
    const QVector<double> &columnWeights() const noexcept { return columnWeights_; }
    const QVector<LayoutCell> &cells() const noexcept { return cells_; }

    bool setDimensions(int rows, int columns, QString *error = nullptr);
    bool setRowWeights(const QVector<double> &weights, QString *error = nullptr);
    bool setColumnWeights(const QVector<double> &weights, QString *error = nullptr);
    bool resizeColumnDivider(int divider, double firstWeight, double secondWeight,
                             QString *error = nullptr);
    bool resizeRowDivider(int divider, double firstWeight, double secondWeight,
                          QString *error = nullptr);

    bool mergeCells(int firstId, int secondId, QString *error = nullptr);
    bool splitCell(int cellId, Qt::Orientation orientation, QString *error = nullptr);

    bool validate(QString *error = nullptr) const;
    QString toJson() const;
    static bool fromJson(const QString &json, LayoutModel *out, QString *error = nullptr);

private:
    int nextCellId() const noexcept;
    bool replaceWeights(QVector<double> *target, const QVector<double> &weights,
                        const char *axis, QString *error);
    void setError(QString *error, const QString &message) const;

    QVector<double> rowWeights_;
    QVector<double> columnWeights_;
    QVector<LayoutCell> cells_;
};
