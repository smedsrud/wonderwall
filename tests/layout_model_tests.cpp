#include "core/layout/layout_model.h"

#include <QCoreApplication>
#include <QDebug>

#include <cmath>
#include <cstdlib>

namespace {
void require(bool condition, const char *message)
{
    if (!condition) {
        qCritical() << "FAILED:" << message;
        std::exit(EXIT_FAILURE);
    }
}

QString profileWithCell(const char *cellJson)
{
    return QStringLiteral(R"({"version":1,"rowWeights":[1],"columnWeights":[1],"cells":[%1]})")
        .arg(QString::fromLatin1(cellJson));
}

const LayoutCell *findCell(const LayoutModel &model, int id)
{
    for (const auto &cell : model.cells()) {
        if (cell.id == id)
            return &cell;
    }
    return nullptr;
}

void testBasicEditing()
{
    QString error;
    LayoutModel model = LayoutModel::standardThreeCell();
    require(model.validate(&error), "standard three-cell layout validates");
    require(model.cells().size() == 3, "standard layout has three cells");

    require(model.mergeCells(2, 3, &error), "adjacent right-hand cells merge");
    require(model.cells().size() == 2, "merge reduces cell count");
    require(model.validate(&error), "merged layout validates");

    int mergedId = -1;
    for (const auto &cell : model.cells()) {
        if (cell.column == 1 && cell.columnSpan == 1 && cell.rowSpan == 2)
            mergedId = cell.id;
    }
    require(mergedId > 0, "merged cell spans both rows");
    require(model.splitCell(mergedId, Qt::Vertical, &error), "merged cell splits vertically");
    require(model.cells().size() == 3, "split restores three cells");

    require(model.resizeColumnDivider(0, 2.0, 1.0, &error), "column divider resizes");
    require(std::abs(model.columnWeights()[0] + model.columnWeights()[1] - 2.0) < 1e-9,
            "divider preserves combined track weight");
    require(model.resizeRowDivider(0, 1.0, 3.0, &error), "row divider resizes");

    const QString json = model.toJson();
    LayoutModel restored;
    require(LayoutModel::fromJson(json, &restored, &error), "JSON profile round trips");
    require(restored.validate(&error), "restored layout validates");
    require(restored.cells().size() == model.cells().size(), "round trip preserves cell count");

    require(!LayoutModel::fromJson(QStringLiteral("{broken"), &restored, &error),
            "malformed JSON is rejected");
    require(!model.mergeCells(1, 9999, &error), "unknown cell ID is rejected");
}

void testConstructorsAreValid()
{
    QString error;
    require(LayoutModel().validate(&error), "default model is a valid 1x1 grid");
    LayoutModel tooSmall(0, 5);
    require(tooSmall.validate(&error) && tooSmall.rows() == 1 && tooSmall.columns() == 5,
            "invalid row count is clamped to 1");
    LayoutModel tooLarge(1000, 1);
    require(tooLarge.validate(&error) && tooLarge.rows() == LayoutModel::maxTracks(),
            "oversized row count is clamped to the maximum");
    LayoutModel empty;
    require(LayoutModel::fromJson(empty.toJson(), &empty, &error),
            "default model serializes to a loadable profile");
}

void testJsonRejectsOverflowAndFractions()
{
    QString error;
    LayoutModel model;
    require(!LayoutModel::fromJson(profileWithCell(
                R"({"id":1,"row":2147483647,"column":0,"rowSpan":1,"columnSpan":1})"),
                &model, &error),
            "row near INT_MAX is rejected without overflow");
    require(!LayoutModel::fromJson(profileWithCell(
                R"({"id":1,"row":0,"column":0,"rowSpan":2147483647,"columnSpan":1})"),
                &model, &error),
            "huge span is rejected");
    require(!LayoutModel::fromJson(profileWithCell(
                R"({"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1e300})"),
                &model, &error),
            "span outside int range is rejected");
    require(!LayoutModel::fromJson(profileWithCell(
                R"({"id":1,"row":0.7,"column":0,"rowSpan":1,"columnSpan":1})"),
                &model, &error),
            "fractional row is rejected instead of rounded to 0");
    require(!LayoutModel::fromJson(profileWithCell(
                R"({"id":1.5,"row":0,"column":0,"rowSpan":1,"columnSpan":1})"),
                &model, &error),
            "fractional ID is rejected");
    require(!LayoutModel::fromJson(QStringLiteral(
                R"({"version":1.5,"rowWeights":[1],"columnWeights":[1],"cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]})"),
                &model, &error),
            "fractional version is rejected");
    require(!LayoutModel::fromJson(QStringLiteral(
                R"({"version":1,"rowWeights":[0.00000001],"columnWeights":[1],"cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]})"),
                &model, &error),
            "track weight below the minimum is rejected");
    require(LayoutModel::fromJson(profileWithCell(
                R"({"id":1,"row":0,"column":0,"rowSpan":1.0,"columnSpan":1})"),
                &model, &error),
            "whole-number doubles such as 1.0 are accepted");
}

void testDividerKeepsMinimumTrackSize()
{
    QString error;
    LayoutModel model(1, 2);
    require(model.resizeColumnDivider(0, 1e-12, 1.0, &error), "extreme drag is accepted");
    require(model.columnWeights()[0] >= LayoutModel::minWeight(),
            "dragged track is clamped to the minimum weight");
    require(std::abs(model.columnWeights()[0] + model.columnWeights()[1] - 2.0) < 1e-9,
            "clamped resize preserves combined weight");
    require(model.resizeColumnDivider(0, 1.0, 1e-12, &error) &&
                model.columnWeights()[1] >= LayoutModel::minWeight(),
            "second track is clamped as well");
    require(!model.setColumnWeights({1.0, 1e-9}, &error), "tiny explicit weight is rejected");
}

void testSplitSingleTrackCell()
{
    QString error;
    LayoutModel model = LayoutModel::standardThreeCell();
    require(model.splitCell(2, Qt::Horizontal, &error), "1x1 cell can be split side by side");
    require(model.validate(&error), "layout is valid after single-track split");
    require(model.columns() == 3 && model.cells().size() == 4, "split adds one column and one cell");
    const LayoutCell *left = findCell(model, 1);
    const LayoutCell *below = findCell(model, 3);
    require(left && left->columnSpan == 1, "cells left of the new track keep their span");
    require(below && below->columnSpan == 2, "neighbour crossing the new track widens");
    require(std::abs(model.columnWeights()[1] + model.columnWeights()[2] - 1.0) < 1e-9,
            "new tracks split the original weight, so geometry is unchanged");

    require(model.splitCell(1, Qt::Vertical, &error), "spanning cell splits without a new row");
    require(model.rows() == 2, "no row is added when the cell already spans two rows");
}

void testInsertTracks()
{
    QString error;
    LayoutModel model = LayoutModel::standardThreeCell();
    require(model.insertColumn(1, &error), "column can be inserted");
    require(model.columns() == 3 && model.cells().size() == 3, "insert keeps the cell count");
    require(model.insertRow(0, &error), "row can be inserted");
    require(findCell(model, 1)->rowSpan == 3, "merged cell grows over inserted row");
    require(!model.insertRow(99, &error), "out-of-range insert is rejected");

    LayoutModel full(LayoutModel::maxTracks(), 1);
    require(!full.insertRow(0, &error), "insert beyond the maximum track count is rejected");
}

void testFailedEditsLeaveModelUnchanged()
{
    QString error;
    LayoutModel model = LayoutModel::standardThreeCell();
    const QString before = model.toJson();
    require(!model.mergeCells(1, 3, &error), "cells without a shared full edge do not merge");
    require(model.toJson() == before, "failed merge leaves model unchanged");

    LayoutModel full(1, LayoutModel::maxTracks());
    const QString fullBefore = full.toJson();
    require(!full.splitCell(1, Qt::Horizontal, &error), "split fails at the track limit");
    require(full.toJson() == fullBefore, "failed split leaves model unchanged");
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    testBasicEditing();
    testConstructorsAreValid();
    testJsonRejectsOverflowAndFractions();
    testDividerKeepsMinimumTrackSize();
    testSplitSingleTrackCell();
    testInsertTracks();
    testFailedEditsLeaveModelUnchanged();

    qInfo() << "All WonderWall layout model tests passed.";
    return EXIT_SUCCESS;
}
