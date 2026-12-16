// Core tests: standard library only, run on every platform.
#include "core/json/json.h"
#include "core/layout/layout_model.h"
#include "core/process/command_line.h"
#include "core/profile/profile.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace ww;

namespace {
int checks = 0;

void require(bool condition, const char *message)
{
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

std::string profileWithCell(const char *cellJson)
{
    return std::string(R"({"version":1,"rowWeights":[1],"columnWeights":[1],"cells":[)") +
           cellJson + "]}";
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
    std::string error;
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
    require(model.splitCell(mergedId, Orientation::Vertical, &error), "merged cell splits vertically");
    require(model.cells().size() == 3, "split restores three cells");

    require(model.resizeColumnDivider(0, 2.0, 1.0, &error), "column divider resizes");
    require(std::abs(model.columnWeights()[0] + model.columnWeights()[1] - 2.0) < 1e-9,
            "divider preserves combined track weight");
    require(model.resizeRowDivider(0, 1.0, 3.0, &error), "row divider resizes");

    const std::string json = model.toJson();
    LayoutModel restored;
    require(LayoutModel::fromJson(json, &restored, &error), "JSON profile round trips");
    require(restored.validate(&error), "restored layout validates");
    require(restored.cells().size() == model.cells().size(), "round trip preserves cell count");

    require(!LayoutModel::fromJson("{broken", &restored, &error),
            "malformed JSON is rejected");
    require(!model.mergeCells(1, 9999, &error), "unknown cell ID is rejected");
}

void testConstructorsAreValid()
{
    std::string error;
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
    std::string error;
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
    require(!LayoutModel::fromJson(std::string(
                R"({"version":1.5,"rowWeights":[1],"columnWeights":[1],"cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]})"),
                &model, &error),
            "fractional version is rejected");
    require(!LayoutModel::fromJson(std::string(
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
    std::string error;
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
    std::string error;
    LayoutModel model = LayoutModel::standardThreeCell();
    require(model.splitCell(2, Orientation::Horizontal, &error), "1x1 cell can be split side by side");
    require(model.validate(&error), "layout is valid after single-track split");
    require(model.columns() == 3 && model.cells().size() == 4, "split adds one column and one cell");
    const LayoutCell *left = findCell(model, 1);
    const LayoutCell *below = findCell(model, 3);
    require(left && left->columnSpan == 1, "cells left of the new track keep their span");
    require(below && below->columnSpan == 2, "neighbour crossing the new track widens");
    require(std::abs(model.columnWeights()[1] + model.columnWeights()[2] - 1.0) < 1e-9,
            "new tracks split the original weight, so geometry is unchanged");

    require(model.splitCell(1, Orientation::Vertical, &error), "spanning cell splits without a new row");
    require(model.rows() == 2, "no row is added when the cell already spans two rows");
}

void testInsertTracks()
{
    std::string error;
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
    std::string error;
    LayoutModel model = LayoutModel::standardThreeCell();
    const std::string before = model.toJson();
    require(!model.mergeCells(1, 3, &error), "cells without a shared full edge do not merge");
    require(model.toJson() == before, "failed merge leaves model unchanged");

    LayoutModel full(1, LayoutModel::maxTracks());
    const std::string fullBefore = full.toJson();
    require(!full.splitCell(1, Orientation::Horizontal, &error), "split fails at the track limit");
    require(full.toJson() == fullBefore, "failed split leaves model unchanged");
}

void testCellGeometry()
{
    LayoutModel model = LayoutModel::standardThreeCell();
    const Rect area{0, 0, 1280, 800};
    require(model.cellRect(1, area) == Rect{0, 0, 640, 800}, "left cell covers the left half");
    require(model.cellRect(2, area) == Rect{640, 0, 640, 400}, "top right cell");
    require(model.cellRect(3, area) == Rect{640, 400, 640, 400}, "bottom right cell");

    // Odd sizes and uneven weights: cells must tile the area exactly.
    LayoutModel uneven(3, 3);
    std::string error;
    require(uneven.setColumnWeights({1.0, 2.0, 1.3}, &error), "uneven weights accepted");
    const Rect odd{7, 11, 1001, 767};
    const auto rects = uneven.cellRects(odd);
    long long areaSum = 0;
    for (const auto &r : rects)
        areaSum += static_cast<long long>(r.width) * r.height;
    require(areaSum == static_cast<long long>(odd.width) * odd.height,
            "cells cover the area with no gaps or overlaps");
    require(rects[0].x == 7 && rects[2].x + rects[2].width == 1008,
            "outer edges match the area exactly");
    require(rects[0].x + rects[0].width == rects[1].x, "neighbours share an exact edge");
    require(model.cellRect(99, area) == Rect{}, "unknown cell gives an empty rect");
}

void testJson()
{
    using json::Value;
    std::string error;
    Value v;
    require(json::parse(R"({"a":[1,2.5,-3e2,true,false,null],"b":"\u00e6\u00f8\u00e5 \ud83d\ude00"})", &v, &error),
            "valid document parses");
    require(v.find("a")->asArray().size() == 6, "array length");
    require(v.find("a")->asArray()[1].asNumber() == 2.5, "decimal number");
    require(v.find("b")->asString() == "\xC3\xA6\xC3\xB8\xC3\xA5 \xF0\x9F\x98\x80",
            "unicode escapes decode to UTF-8, including surrogate pairs");

    const char *invalid[] = {
        "", "{", "[1,]", "{\"a\":1,}", "{\"a\":1,\"a\":2}", "01", "1.", ".5", "-", "NaN",
        "Infinity", "1e400", "\"tab\there\"", "\"\\x\"", "\"\\ud800\"", "\"\\udc00x\"",
        "\"\\u0000\"", "\"\xC3\"", "\"\xC0\xAF\"", "\"\xED\xA0\x80\"", "// c\n{}", "{} x",
        "'single'", "[1 2]", "{1:2}", "tru",
    };
    for (const char *text : invalid) {
        Value ignored;
        if (json::parse(text, &ignored, &error)) {
            std::fprintf(stderr, "accepted invalid JSON: %s\n", text);
            require(false, "invalid JSON is rejected");
        }
    }
    require(true, "all invalid JSON samples rejected");

    std::string deep(40, '[');
    deep += std::string(40, ']');
    require(!json::parse(deep, &v, &error), "nesting beyond the depth limit is rejected");
    json::Limits small;
    small.maxBytes = 10;
    require(!json::parse("[1,2,3,4,5,6]", &v, &error, small), "size limit is enforced");
    require(json::parse("\xEF\xBB\xBF{}", &v, &error), "UTF-8 BOM is tolerated");

    // Locale independence: a Norwegian locale formats 0.5 as "0,5".
    const char *previous = std::setlocale(LC_ALL, nullptr);
    const std::string saved = previous ? previous : "C";
    if (std::setlocale(LC_ALL, "nb_NO.UTF-8") || std::setlocale(LC_ALL, "de_DE.UTF-8")) {
        require(json::parse("[0.5]", &v, &error) && v.asArray()[0].asNumber() == 0.5,
                "parsing ignores a comma-decimal locale");
        require(json::formatNumber(0.5) == "0.5", "formatting ignores a comma-decimal locale");
    }
    std::setlocale(LC_ALL, saved.c_str());

    require(json::formatNumber(3) == "3" && json::formatNumber(0.1) == "0.1",
            "numbers format shortest");
    Value round;
    require(json::parse(json::serialize(v), &round) && json::serialize(round) == json::serialize(v),
            "serialize round trips");
}

void testProfile()
{
    std::string error;
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    profile.apps = {{1, "Browser", {"firefox", "--kiosk", "https://example.org"}},
                    {3, "", {"C:\\Program Files\\App\\app.exe", "a b"}}};
    require(profile.validate(&error), "profile validates");

    Profile loaded;
    require(Profile::fromJson(profile.toJson(), &loaded, &error), "profile round trips");
    require(loaded.toJson() == profile.toJson(), "round trip is exact");
    require(loaded.appForCell(1) && loaded.appForCell(1)->command.size() == 3, "argv preserved");
    require(loaded.appForCell(2) == nullptr, "cell without app has none");

    const auto reject = [&](const std::string &text, const char *what) {
        Profile p;
        require(!Profile::fromJson(text, &p, &error), what);
    };
    const std::string layout = LayoutModel::standardThreeCell().toJson();
    reject(R"({"version":2,"layout":)" + layout + "}", "unknown profile version is rejected");
    reject(R"({"version":1})", "profile without layout is rejected");
    reject(R"({"version":1,"layout":)" + layout + R"(,"apps":[{"cell":9,"command":["x"]}]})",
           "app for a missing cell is rejected");
    reject(R"({"version":1,"layout":)" + layout +
               R"(,"apps":[{"cell":1,"command":["x"]},{"cell":1,"command":["y"]}]})",
           "two apps in one cell are rejected");
    reject(R"({"version":1,"layout":)" + layout + R"(,"apps":[{"cell":1,"command":[]}]})",
           "empty command is rejected");
    reject(R"({"version":1,"layout":)" + layout + R"(,"apps":[{"cell":1,"command":"x y"}]})",
           "shell-string command is rejected; argv lists only");
    reject(R"({"version":1,"layout":)" + layout + R"(,"apps":[{"cell":1,"command":[1]}]})",
           "non-string argument is rejected");
    reject(R"({"version":1,"restart":"yes","layout":)" + layout + "}", "non-bool restart is rejected");
    reject(R"({"version":1,"layuot":)" + layout + "}", "misspelled field is reported, not ignored");
}

void testWindowsCommandLine()
{
    require(windowsCommandLine({"notepad.exe", "file.txt"}) == "notepad.exe file.txt", "plain args");
    require(windowsCommandLine({"C:\\Program Files\\a.exe", "x"}) == "\"C:\\Program Files\\a.exe\" x",
            "program path with spaces is quoted");
    require(windowsCommandLine({"a.exe", "two words"}) == "a.exe \"two words\"", "spaces quoted");
    require(windowsCommandLine({"a.exe", ""}) == "a.exe \"\"", "empty argument kept");
    require(windowsCommandLine({"a.exe", "say \"hi\""}) == "a.exe \"say \\\"hi\\\"\"", "quotes escaped");
    require(windowsCommandLine({"a.exe", "C:\\dir with space\\"}) == "a.exe \"C:\\dir with space\\\\\"",
            "trailing backslash doubled before closing quote");
    require(windowsCommandLine({"a.exe", "C:\\no\\space"}) == "a.exe C:\\no\\space",
            "backslashes without quotes are literal");
}
}

int main()
{
    testBasicEditing();
    testConstructorsAreValid();
    testJsonRejectsOverflowAndFractions();
    testDividerKeepsMinimumTrackSize();
    testSplitSingleTrackCell();
    testInsertTracks();
    testFailedEditsLeaveModelUnchanged();
    testCellGeometry();
    testJson();
    testProfile();
    testWindowsCommandLine();
    std::printf("All %d WonderWall core checks passed.\n", checks);
    return EXIT_SUCCESS;
}
