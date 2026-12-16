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
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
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

    qInfo() << "All WonderWall layout model tests passed.";
    return EXIT_SUCCESS;
}
