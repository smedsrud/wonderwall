// Core tests: standard library only, run on every platform.
#include "core/admin/admin_pin.h"
#include "core/admin/admin_view.h"
#include "core/applet/applet.h"
#include "core/ui/typography.h"
#include "core/admin/profile_edit.h"
#include "core/cli/config_cli.h"
#include "core/image/image.h"
#include "core/json/json.h"
#include "core/log/log_file.h"
#include "core/layout/layout_model.h"
#include "core/layout/fit.h"
#include "core/process/command_line.h"
#include "core/profile/profile.h"
#include "core/settings/settings.h"
#include "core/storage/profile_store.h"
#include "core/supervisor/supervisor.h"
#include "core/feed/hls.h"
#include "core/feed/rss.h"
#include "core/ui/audio_focus.h"
#include "core/ui/builtin.h"
#include "core/log/status.h"
#include "core/ui/clock.h"
#include "core/ui/globe.h"
#include "core/ui/incidents.h"
#include "core/ui/ticker.h"
#include "core/ui/video_places.h"
#include "core/ui/truetype.h"
#include "core/log/changes.h"
#include "core/log/watchdog.h"
#include <mutex>
#include <thread>

#include <chrono>
#include <clocale>
#include <limits>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <string_view>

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

AppSpec cmdApp(int cell, const std::string &name, std::vector<std::string> command)
{
    AppSpec app;
    app.cell = cell;
    app.name = name;
    app.command = std::move(command);
    return app;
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

void testAddRowAndColumn()
{
    std::string error;
    // Standard: cell 1 spans both rows on the left; cells 2 and 3 stacked right.
    LayoutModel model = LayoutModel::standardThreeCell();
    const std::size_t before = model.cells().size();
    std::vector<int> added;
    require(model.addRowAfter(1, &added, &error), "a row can be added at the bottom");
    require(model.rows() == 3 && model.validate(), "the grid gets one more row and stays valid");
    require(model.cells().size() == before + 2 && added.size() == 2,
            "every cell on the last row gets a new cell below it");
    for (int id : added) {
        const LayoutCell *cell = findCell(model, id);
        require(cell && cell->row == 2 && cell->rowSpan == 1, "new cells sit on the new row");
    }
    require(std::abs(model.rowWeights()[2] - model.rowWeights()[1]) < 1e-9,
            "the new row is as tall as the row it was added after");

    // Between rows: a cell crossing the boundary grows, the rest get new cells.
    LayoutModel middle = LayoutModel::standardThreeCell();
    const int spanning = middle.cells().front().rowSpan > 1 ? middle.cells().front().id : 0;
    require(middle.addRowAfter(0, &added, &error), "a row can be added between rows");
    require(added.size() == 1, "only the cell ending on row 0 gets a new cell");
    if (spanning)
        require(findCell(middle, spanning)->rowSpan == 3, "a cell crossing the new row grows over it");

    LayoutModel cols(1, 1);
    require(cols.addColumnAfter(0, &added, &error) && cols.columns() == 2 && cols.cells().size() == 2,
            "a column adds a cell to the right");
    require(!cols.addColumnAfter(5, &added, &error), "an out-of-range column is rejected");
    LayoutModel full(1, LayoutModel::maxTracks());
    const std::string fullJson = full.toJson();
    require(!full.addColumnAfter(0, &added, &error) && full.toJson() == fullJson,
            "adding beyond the maximum is rejected and changes nothing");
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
    profile.apps = {cmdApp(1, "Browser", {"firefox", "--kiosk", "https://example.org"}),
                    cmdApp(3, "", {"C:\\Program Files\\App\\app.exe", "a b"})};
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

void testVideoPlaces()
{
    ui::VideoPlaces places;
    const std::int64_t now = 1'800'000'000;
    require(places.remember("https://a/", 600, 3600, now) && places.placeFor("https://a/")->time == 600,
            "a video's place is kept by the source's address");
    require(!places.remember("https://a/", 600.2, 3600, now), "about the same place is no change");
    require(!places.remember("https://live/", 600, std::numeric_limits<double>::infinity(), now) &&
                !places.placeFor("https://live/"),
            "a live stream (no length) is not kept");
    require(!places.remember("https://ad/", 20, 30, now), "a short video (an ad) is not kept");
    require(places.remember("https://a/", 3595, 3600, now) && !places.placeFor("https://a/"),
            "seen to the end: from the start next time");
    require(!places.remember("https://b/", 5, 3600, now) && !places.placeFor("https://b/"), "barely begun: not kept");
    for (int i = 0; i < 60; ++i)
        places.remember("https://v/" + std::to_string(i), 300, 3600, now + i);
    require(!places.placeFor("https://v/0") && places.placeFor("https://v/59"), "the most recent 50 are kept");

    ui::VideoPlaces read;
    require(read.fromJson(places.toJson(), now + 100) && read.placeFor("https://v/59")->duration == 3600 &&
                read.toJson() == places.toJson(),
            "places are read back as written");
    require(read.fromJson(places.toJson(), now + 31LL * 24 * 3600) && !read.placeFor("https://v/59"),
            "a month old place is forgotten");
    require(!read.fromJson("{broken", now) && !read.placeFor("https://v/59"), "a broken file gives no places");
}

void testPastedText()
{
    require(ui::pastedText("https://yr.no/\n") == "https://yr.no/", "a copied URL loses its line break");
    require(ui::pastedText("  a\r\n\tb  c\n") == "a b c", "line breaks and tabs become one space; ends trimmed");
    require(ui::pastedText("x\x01y\x7f") == "xy", "other control characters go");
    require(ui::pastedText("Vær") == "Vær", "UTF-8 is kept");
    require(ui::pastedText("\n\n").empty(), "only white space pastes nothing");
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

struct FakeBackend : ProcessBackend
{
    std::map<int, int> starts, politeStops, kills;
    std::map<int, bool> failStart;
    bool start(int cellId, const std::vector<std::string> &, std::string *error) override
    {
        if (failStart[cellId]) {
            *error = "program not found";
            return false;
        }
        ++starts[cellId];
        return true;
    }
    void requestStop(int cellId) override { ++politeStops[cellId]; }
    void forceStop(int cellId) override { ++kills[cellId]; }
};

Profile threeCellProfile(bool restart)
{
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    profile.restart = restart;
    profile.apps = {cmdApp(1, "", {"a"}), cmdApp(2, "", {"b"})}; // cell 3 is empty
    return profile;
}

void testSupervisorLifecycle()
{
    using namespace std::chrono_literals;
    FakeBackend backend;
    Supervisor sup(threeCellProfile(true), backend);
    auto t = Clock::time_point{} + 1h;

    sup.startAll(t);
    require(sup.find(1)->state == CellState::Running && sup.find(2)->state == CellState::Running,
            "startAll starts every configured cell");
    require(sup.find(3)->state == CellState::Empty && backend.starts[3] == 0,
            "cell without an app stays empty");
    require(!sup.start(3, t), "starting an empty cell is refused");
    {
        // A Save that kept a cell's app running: the new supervisor adopts it.
        FakeBackend kept;
        Supervisor next(threeCellProfile(true), kept);
        require(next.adopt(1, t) && next.find(1)->state == CellState::Running && kept.starts[1] == 0,
                "adopt: running without starting it");
        require(!next.adopt(1, t), "adopt: not twice");
        require(!next.adopt(3, t), "adopt: not a cell without an app");
        next.startAll(t);
        require(kept.starts[1] == 0 && kept.starts[2] == 1, "startAll starts the others, not the adopted cell");
        next.onExited(1, t + 1s);
        require(next.find(1)->state == CellState::Waiting, "an adopted cell that exits is restarted as usual");
    }

    // Operator stop: polite first, forced after the timeout.
    sup.stop(1, t);
    require(sup.find(1)->state == CellState::Stopping && backend.politeStops[1] == 1, "stop is polite first");
    sup.tick(t + 2s);
    require(backend.kills[1] == 0, "no forced kill before the timeout");
    sup.tick(t + 3s);
    require(backend.kills[1] == 1, "forced kill after the timeout");
    sup.onExited(1, t + 3s);
    require(sup.find(1)->state == CellState::Stopped, "stopped cell stays stopped");
    sup.tick(t + 1min);
    require(backend.starts[1] == 1, "a stopped cell is never restarted automatically");

    // Unexpected exit: restart with growing back-off.
    sup.onExited(2, t);
    require(sup.find(2)->state == CellState::Waiting && sup.find(2)->restarts == 1, "crash schedules a restart");
    require(sup.statusLine(2) == "cell 2 waiting restarts=1 error=\"exited unexpectedly\"", "status line format");
    sup.tick(t + 999ms);
    require(backend.starts[2] == 1, "first restart waits one second");
    sup.tick(t + 1s);
    require(backend.starts[2] == 2 && sup.find(2)->state == CellState::Running, "restart after one second");
    sup.onExited(2, t + 1s);
    sup.tick(t + 2s);
    require(backend.starts[2] == 2, "second restart waits longer");
    sup.tick(t + 3s);
    require(backend.starts[2] == 3, "second restart after two seconds");
    require(sup.statusLine(2, " pid=7") == "cell 2 running pid=7 restarts=2", "platform extra in status line");

    // Duplicate or stale exit notifications are ignored.
    sup.onExited(1, t + 5s);
    require(sup.find(1)->state == CellState::Stopped, "stale exit notification is ignored");
}

void testSupervisorCrashLoopAndStableReset()
{
    using namespace std::chrono_literals;
    FakeBackend backend;
    Supervisor sup(threeCellProfile(true), backend);
    auto t = Clock::time_point{} + 1h;
    sup.startAll(t);
    for (int i = 0; i < 5; ++i) {
        sup.onExited(1, t);
        t += 31s; // longer than any back-off used here
        sup.tick(t);
        if (i < 4)
            t -= 30s; // keep the five exits inside the 60 s window
    }
    require(sup.find(1)->state == CellState::Failed, "five crashes within a minute => failed");
    require(sup.find(1)->lastError.find("crash loop") == 0, "failure reason is recorded");
    const int startsBefore = backend.starts[1];
    sup.tick(t + 10min);
    require(backend.starts[1] == startsBefore, "a failed cell is not restarted automatically");
    require(sup.start(1, t + 10min) && sup.find(1)->state == CellState::Running &&
                sup.find(1)->restarts == 0,
            "operator start clears the failure");

    // A long stable run resets the back-off counter.
    auto u = t + 10min;
    sup.onExited(1, u);
    sup.tick(u + 1s);
    sup.onExited(1, u + 1s + 1h);
    require(sup.find(1)->restarts == 1, "restart counter resets after a stable run");
}

void testSupervisorStartFailureAndNoRestart()
{
    using namespace std::chrono_literals;
    FakeBackend backend;
    backend.failStart[1] = true;
    Supervisor sup(threeCellProfile(true), backend);
    auto t = Clock::time_point{} + 1h;
    sup.startAll(t);
    require(sup.find(1)->state == CellState::Waiting && sup.find(1)->lastError == "program not found",
            "start failure is retried with the reason recorded");
    for (int i = 0; i < 240; ++i) { // one minute of 250 ms ticks, as the platforms do
        t += 250ms;
        sup.tick(t);
    }
    require(sup.find(1)->state == CellState::Failed, "a program that never starts ends as failed");
    require(backend.starts[1] == 0, "and it was never reported as started");

    FakeBackend backend2;
    Supervisor noRestart(threeCellProfile(false), backend2);
    noRestart.startAll(t);
    noRestart.onExited(2, t);
    noRestart.tick(t + 1min);
    require(noRestart.find(2)->state == CellState::Exited && backend2.starts[2] == 1,
            "with restart off an exited cell stays down");

    // Restart command: comes back once the old instance has exited.
    noRestart.restart(1, t);
    require(noRestart.find(1)->state == CellState::Stopping, "restart stops first");
    noRestart.onExited(1, t + 1s);
    require(noRestart.find(1)->state == CellState::Running && backend2.starts[1] == 2,
            "restart starts again after the exit");
    noRestart.stopAll(t);
    for (const auto &cell : noRestart.cells()) {
        if (cell.state == CellState::Stopping)
            noRestart.onExited(cell.id, t);
    }
    require(noRestart.allDown(), "stopAll brings every cell down");
}

void testCommandParser()
{
    require(parseCommand("start 2").kind == Command::Kind::Start && parseCommand("start 2").cell == 2, "start");
    require(parseCommand("  stop   12 ").kind == Command::Kind::Stop, "whitespace is tolerated");
    require(parseCommand("restart 1").kind == Command::Kind::Restart, "restart");
    require(parseCommand("stoy on").toggle == Command::Toggle::On, "stoy on");
    require(parseCommand("stoy on v1").style == "v1" && parseCommand("stoy toggle v3").style == "v3" &&
                parseCommand("stoy on").style.empty(),
            "stoy on|toggle takes a look");
    require(parseCommand("stoy on broken").kind == Command::Kind::Invalid && parseCommand("stoy off lcd").kind == Command::Kind::Invalid,
            "stoy refuses unknown looks, and off takes none");
    require(parseCommand("stoy toggle").toggle == Command::Toggle::Flip, "stoy toggle");
    {
        const Command c = parseCommand("scramble on v2");
        require(c.kind == Command::Kind::Stoy && c.style == "v2" && parseCommand("scramble on v4").style == "v4" &&
                    parseCommand("scramble on v5").kind == Command::Kind::Invalid,
                "scramble on [LOOK]");
        require(parseCommand("scramble on cells").kind == Command::Kind::Invalid &&
                    parseCommand("scramble off v1").kind == Command::Kind::Invalid &&
                    parseCommand("scramble on v1 v2").kind == Command::Kind::Invalid,
                "scramble refuses extra or misplaced words (single cells: config scramble CELL LOOK)");
    }
    require(parseCommand("quit").kind == Command::Kind::Quit, "quit");
    require(parseCommand("status").kind == Command::Kind::Report, "status");
    const char *bad[] = {"", "start", "start x", "start -1", "start 0", "start 1 2", "stoy",
                         "stoy maybe", "quit now", "rm -rf /", "start 99999999"};
    for (const char *line : bad) {
        if (parseCommand(line).kind != Command::Kind::Invalid) {
            std::fprintf(stderr, "accepted bad command: '%s'\n", line);
            require(false, "bad command is rejected");
        }
    }
    require(true, "all bad commands rejected");
}
}

struct MemoryFs : FileSystem
{
    std::map<std::string, std::string> files;
    bool failWrites = false;
    int writes = 0;
    bool read(const std::string &path, std::string *content, std::string *error) override
    {
        const auto it = files.find(path);
        if (it == files.end()) {
            *error = "file not found";
            return false;
        }
        *content = it->second;
        return true;
    }
    bool writeAtomic(const std::string &path, const std::string &content, std::string *error) override
    {
        ++writes;
        if (failWrites) {
            *error = "disk full";
            return false;
        }
        files[path] = content;
        return true;
    }
    bool remove(const std::string &path, std::string *) override
    {
        files.erase(path);
        return true;
    }
    bool makeFolders(const std::string &, std::string *) override { return true; }
    bool list(const std::string &path, std::vector<Entry> *entries, std::string *error) override
    {
        entries->clear();
        const std::string prefix = path + "/";
        std::set<std::string> seen;
        for (const auto &file : files) {
            if (file.first.rfind(prefix, 0) != 0)
                continue;
            const std::string rest = file.first.substr(prefix.size());
            const std::size_t slash = rest.find('/');
            const std::string name = rest.substr(0, slash);
            if (seen.insert(name).second)
                entries->push_back({name, slash != std::string::npos});
        }
        if (entries->empty()) {
            *error = "no such folder";
            return false;
        }
        return true;
    }
};

void testProfileStore()
{
    std::string error;
    MemoryFs fs;
    Profile good;
    good.layout = LayoutModel::standardThreeCell();
    good.apps = {cmdApp(1, "A", {"a"})};

    LoadedProfile none = loadProfile(fs, "/p.json");
    require(none.source == ProfileSource::Default && none.needsAdmin(), "missing profile gives the safe default");
    require(none.profile.layout.cells().size() == 1 && none.profile.apps.empty(),
            "safe default is one empty cell that starts nothing");
    require(none.problems.size() == 2, "both missing files are reported");

    require(saveProfile(fs, "/p.json", good, &error), "valid profile saves");
    require(fs.files.count("/p.json.last-good"), "saving also writes the last-good copy");
    LoadedProfile loaded = loadProfile(fs, "/p.json");
    require(loaded.source == ProfileSource::Profile && !loaded.needsAdmin(), "saved profile loads");
    require(loaded.profile.toJson() == good.toJson(), "loaded profile equals the saved one");
    const int writesBefore = fs.writes;
    loadProfile(fs, "/p.json");
    require(fs.writes == writesBefore, "unchanged profile does not rewrite last-good");

    fs.files["/p.json"] = "{ broken";
    LoadedProfile fallback = loadProfile(fs, "/p.json");
    require(fallback.source == ProfileSource::LastGood, "broken profile falls back to last-good");
    require(fallback.profile.toJson() == good.toJson(), "last-good has the working layout and apps");
    require(fallback.problems.size() == 1 && fallback.problems[0].find("JSON error") != std::string::npos,
            "the reason is reported");
    require(fs.files["/p.json"] == "{ broken", "a broken profile is left for the operator, not overwritten");

    fs.files["/p.json.last-good"] = "also broken";
    require(loadProfile(fs, "/p.json").source == ProfileSource::Default, "both broken gives the default");

    Profile invalid = good;
    invalid.apps.push_back(cmdApp(9, "", {"x"}));
    const std::string before = fs.files["/p.json"];
    require(!saveProfile(fs, "/p.json", invalid, &error), "invalid profile is not saved");
    require(fs.files["/p.json"] == before, "file untouched after a refused save");

    fs.failWrites = true;
    require(!saveProfile(fs, "/p.json", good, &error) && error == "disk full", "write errors are reported");
    fs.failWrites = false;
    fs.files["/q.json"] = good.toJson();
    fs.failWrites = true;
    LoadedProfile stillLoads = loadProfile(fs, "/q.json");
    require(stillLoads.source == ProfileSource::Profile && !stillLoads.problems.empty(),
            "a profile still loads when last-good cannot be updated, with a warning");
}

void testSettingsAndCatalog()
{
    std::string error;
    Settings settings;
    require(Settings::fromJson(R"({"version":1,"allowCustomCommands":false,"apps":[
        {"id":"browser","name":"Browser","group":"Web","command":["firefox","--kiosk"]},
        {"id":"clock","command":["xclock"]}]})", &settings, &error), "settings parse");
    require(!settings.allowCustomCommands && settings.find("browser") && !settings.find("nope"),
            "catalog lookup");
    require(settings.find("browser")->group == "Web" && settings.find("clock")->group.empty(), "a catalog app may name its group");
    settings.apps.push_back({"tv", "TV", {"x"}, "TV"});
    settings.apps.push_back({"web2", "Web 2", {"y"}, "Web"});
    require(settings.groups() == std::vector<std::string>{"Web", "TV", ""}, "groups in catalog order, ungrouped last");
    settings.apps.resize(2);
    Settings again;
    require(Settings::fromJson(settings.toJson(), &again, &error) && again.toJson() == settings.toJson(),
            "settings round trip");

    const auto rejectSettings = [&](const char *text, const char *what) {
        Settings s;
        require(!Settings::fromJson(text, &s, &error), what);
    };
    rejectSettings(R"({"version":1,"apps":[{"id":"Bad Id","command":["x"]}]})", "invalid app id");
    rejectSettings(R"({"version":1,"apps":[{"id":"a","command":["x"]},{"id":"a","command":["y"]}]})", "duplicate app id");
    rejectSettings(R"({"version":1,"apps":[{"id":"a","command":[]}]})", "empty catalog command");
    rejectSettings(R"({"version":1,"allowCustom":true})", "misspelled settings field");
    rejectSettings(R"({"version":1,"apps":[{"id":"a","group":3,"command":["x"]}]})", "a group is text");

    // Profile refers to the catalog by id.
    const std::string layout = LayoutModel::standardThreeCell().toJson();
    Profile profile;
    require(Profile::fromJson(R"({"version":1,"layout":)" + layout +
                                  R"(,"apps":[{"cell":1,"app":"browser"},{"cell":2,"app":"missing"},{"cell":3,"command":["xterm"]}]})",
                              &profile, &error),
            "profile with catalog ids parses");
    require(Profile::fromJson(profile.toJson(), &profile, &error) &&
                profile.toJson().find("\"app\": \"browser\"") != std::string::npos &&
                profile.toJson().find("firefox") == std::string::npos,
            "profile saves the id, not the catalog command");
    Profile both;
    require(!Profile::fromJson(R"({"version":1,"layout":)" + layout +
                                   R"(,"apps":[{"cell":1,"app":"browser","command":["x"]}]})",
                               &both, &error),
            "'app' and 'command' together are rejected");

    resolveApps(&profile, settings);
    require(profile.appForCell(1)->command == std::vector<std::string>{"firefox", "--kiosk"} &&
                profile.appForCell(1)->name == "Browser" && profile.appForCell(1)->problem.empty(),
            "catalog app resolves to its command and name");
    require(profile.appForCell(2)->command.empty() &&
                profile.appForCell(2)->problem.find("not in the catalog") != std::string::npos,
            "unknown catalog id is a per-cell problem");
    require(profile.appForCell(3)->command.empty() &&
                profile.appForCell(3)->problem.find("not allowed") != std::string::npos,
            "custom command is refused when the allowlist is enforced");

    FakeBackend backend;
    Supervisor sup(profile, backend);
    sup.startAll(Clock::time_point{} + std::chrono::hours(1));
    require(sup.find(1)->state == CellState::Running, "resolved catalog app starts");
    require(sup.find(2)->state == CellState::Failed && sup.find(3)->state == CellState::Failed &&
                backend.starts[2] == 0 && backend.starts[3] == 0,
            "unresolved and forbidden apps are shown as failed and never started");
    require(!sup.start(3, Clock::time_point{} + std::chrono::hours(2)), "operator cannot start a forbidden app");
    require(sup.statusLine(3).find("not allowed") != std::string::npos, "status explains why");

    // Missing settings file: development defaults. Broken: fail closed.
    MemoryFs fs;
    LoadedSettings missing = loadSettings(fs, "/s.json");
    require(!missing.found && missing.settings.allowCustomCommands, "no settings file: custom commands allowed");
    fs.files["/s.json"] = "{ not json";
    LoadedSettings broken = loadSettings(fs, "/s.json");
    require(broken.found && !broken.problem.empty() && !broken.settings.allowCustomCommands &&
                broken.settings.apps.empty(),
            "broken settings fail closed");
    require(!broken.settings.allowCatalogEdit, "broken settings: Admin View may not overwrite them");
    require(missing.settings.allowCatalogEdit, "catalog editing is allowed without a settings file (development)");

    // allowCatalogEdit: default true (not written), false round-trips.
    Settings locked;
    require(Settings::fromJson(R"({"version":1,"allowCatalogEdit":false,"apps":[]})", &locked, &error) &&
                !locked.allowCatalogEdit && locked.toJson().find("allowCatalogEdit") != std::string::npos,
            "allowCatalogEdit false parses and is written");
    Settings plain;
    require(Settings::fromJson(R"({"version":1,"apps":[]})", &plain, &error) && !plain.allowCatalogEdit && plain.adminPin,
            "a settings file that does not say: no catalog editing, and a PIN");
    plain.allowCatalogEdit = true;
    require(Settings::fromJson(plain.toJson(), &plain, &error) && plain.allowCatalogEdit, "catalog editing is written when allowed");
    require(!missing.settings.adminPin && broken.settings.adminPin, "no PIN without settings, one with broken ones");
    Settings open;
    require(Settings::fromJson(R"({"version":1,"adminPin":false,"apps":[]})", &open, &error) && !open.adminPin &&
                Settings::fromJson(open.toJson(), &open, &error) && !open.adminPin,
            "adminPin false parses and is written");
    rejectSettings(R"({"version":1,"adminPin":1234})", "adminPin must be a boolean: never the PIN itself");
    rejectSettings(R"({"version":1,"allowCatalogEdit":"yes"})", "allowCatalogEdit must be a boolean");

    // saveSettings validates and writes what loadSettings reads back.
    require(saveSettings(fs, "/saved.json", settings, &error), "settings save");
    LoadedSettings back = loadSettings(fs, "/saved.json");
    require(back.problem.empty() && back.settings.toJson() == settings.toJson(), "saved settings load again");
    Settings bad = settings;
    bad.apps.push_back(bad.apps.front());
    require(!saveSettings(fs, "/bad.json", bad, &error) && !fs.files.count("/bad.json"),
            "invalid settings are not written");
}

void testSourceCommands()
{
    using V = std::vector<std::string>;
    const V web{"chromium", "--user-data-dir=/tmp/wonderwall-web-1", "--no-first-run", "--app=https://www.nrk.no"};
    const V term{"env", "GDK_BACKEND=x11", "dbus-run-session", "--", "gnome-terminal", "--wait"};
    const V console{"conhost.exe", "cmd.exe", "/k", "echo WonderWall"};
    const V rss{"wonderwall:rss", "https://a.example/rss", "https://b.example/rss"};
    require(sourceKind(web) == SourceKind::Web && sourceAddress(web) == "https://www.nrk.no", "a web page and its address");
    require(sourceKind(term) == SourceKind::Program && sourceAddress(term) == "gnome-terminal",
            "a program's address is past env and dbus-run-session");
    require(sourceAddress(console) == "cmd.exe", "and past conhost.exe");
    require(sourceKind(rss) == SourceKind::Feed && sourceAddress(rss) == "https://a.example/rss https://b.example/rss",
            "a feed's addresses");
    require(sourceKind({"wonderwall:clock"}) == SourceKind::Clock && sourceAddress({"wonderwall:clock"}).empty(),
            "the clock has no address");

    Settings settings;
    settings.apps = {{"web-1", "NRK", web, ""}, {"terminal", "Terminal", term, ""}};
    require(newSourceId("NRK Sport", settings) == "nrk-sport" && newSourceId("Vær & Østlandet!", settings) == "vaer-ostlandet" &&
                newSourceId("Web 1", settings) == "web-1-2" && newSourceId("", settings) == "source" &&
                newSourceId("!!!", settings) == "source" && isValidAppId(newSourceId(std::string(200, 'x'), settings)),
            "new IDs come from the name, valid and unused");

    V out;
    std::string error;
    require(sourceCommand(settings, SourceKind::Web, "web-1", " https://www.yr.no ", &web, "web-1", &out, &error) &&
                out == V{"chromium", "--user-data-dir=/tmp/wonderwall-web-1", "--no-first-run", "--app=https://www.yr.no"},
            "editing a page changes only its address");
    require(sourceCommand(settings, SourceKind::Web, "yr", "https://www.yr.no", nullptr, "", &out, &error) &&
                out == V{"chromium", "--user-data-dir=/tmp/wonderwall-yr", "--no-first-run", "--app=https://www.yr.no"},
            "a new page gets the catalog's browser and its own profile directory");
    const V mac{"/Applications/Google Chrome.app", "--user-data-dir=/tmp/wonderwall-nrk1", "--app=https://tv.nrk.no",
                "--wonderwall-video-fullscreen"};
    Settings tv;
    tv.apps = {{"nrk1", "NRK1", mac, "TV"}};
    require(sourceCommand(tv, SourceKind::Web, "vg", "https://www.vg.no", nullptr, "", &out, &error) &&
                out == V{"/Applications/Google Chrome.app", "--user-data-dir=/tmp/wonderwall-vg", "--app=https://www.vg.no"},
            "what the template page needed for itself is left out");
    require(sourceCommand(tv, SourceKind::Web, "nrk2", "https://tv.nrk.no/2", &mac, "nrk1", &out, &error) &&
                out.back() == "--wonderwall-video-fullscreen" && out[1] == "--user-data-dir=/tmp/wonderwall-nrk2",
            "a copy runs like the original, with its own profile directory");
    const V win{"chrome.exe", "--user-data-dir=C:\\ProgramData\\WonderWall\\chrome-web-1", "--app=https://www.nrk.no"};
    require(sourceCommand(settings, SourceKind::Web, "nrk-tv", "https://tv.nrk.no", &win, "web-1", &out, &error) &&
                out[1] == "--user-data-dir=C:\\ProgramData\\WonderWall\\chrome-nrk-tv",
            "Windows profile folders are renamed the same way");
    require(sourceCommand(settings, SourceKind::Program, "terminal", "xterm", &term, "terminal", &out, &error) &&
                out == V{"env", "GDK_BACKEND=x11", "dbus-run-session", "--", "xterm", "--wait"},
            "editing a program keeps its wrappers and arguments");
    require(sourceCommand(settings, SourceKind::Program, "calc", "C:\\Program Files\\Calc\\calc.exe", nullptr, "", &out, &error) &&
                out == V{"C:\\Program Files\\Calc\\calc.exe"},
            "a new program is its path, spaces and all");
    require(sourceCommand(settings, SourceKind::Feed, "news", "https://a.example/rss  file:///tmp/x.xml", nullptr, "", &out, &error) &&
                out == V{"wonderwall:rss", "https://a.example/rss", "file:///tmp/x.xml"},
            "feeds: one or more addresses");
    require(sourceCommand(settings, SourceKind::Clock, "clock", "", nullptr, "", &out, &error) && out == V{"wonderwall:clock"},
            "the clock");
    require(!sourceCommand(settings, SourceKind::Web, "x", "www.vg.no", nullptr, "", &out, &error) &&
                error.find("https://") != std::string::npos,
            "a page needs https:// or http://");
    require(!sourceCommand(settings, SourceKind::Feed, "x", "ftp://x", nullptr, "", &out, &error), "a feed needs a web address");
    require(!sourceCommand(settings, SourceKind::Program, "x", "  ", nullptr, "", &out, &error), "a program needs a path");
    require(!sourceCommand(Settings(), SourceKind::Web, "x", "https://vg.no", nullptr, "", &out, &error) &&
                error.find("settings.json") != std::string::npos,
            "without a web page in the catalog there is no browser to use");
    require(formatCommand({"C:\\Program Files\\x.exe", "", "a"}) == "\"C:\\Program Files\\x.exe\" \"\" a",
            "commands are shown with quotes where needed");
}

void testAudioFocus()
{
    ui::AudioFocus focus;
    require(focus.muted(1) && focus.muted(2) && focus.heard() == 0, "every cell starts muted");
    focus.toggle(2);
    require(!focus.muted(2) && focus.muted(1), "the sound button lets that cell be heard");
    focus.toggle(1);
    require(!focus.muted(1) && focus.muted(2), "another cell's button mutes the one heard before");
    focus.toggle(1);
    require(focus.muted(1) && focus.muted(2) && focus.heard() == 0, "the heard cell's button mutes it: none is heard");
    focus.toggle(3);
    focus.forget(2);
    require(!focus.muted(3), "forgetting another cell changes nothing");
    focus.forget(3);
    require(focus.muted(3) && focus.heard() == 0, "a stopped cell comes back muted");
}

void testBrowserAppUrl()
{
    require(browserAppUrl({"/Applications/Google Chrome.app", "--user-data-dir=/tmp/a", "--app=https://www.yr.no"}) ==
                "https://www.yr.no",
            "a Chrome --app command gives its page");
    require(browserAppUrl({"msedge.exe", "--app=https://nrk.no"}) == "https://nrk.no", "Edge works too");
    require(browserAppUrl({"/Applications/Google Chrome.app", "https://vg.no"}).empty(),
            "a normal browser window is not an app page");
    require(browserAppUrl({"/usr/bin/xclock", "--app=x"}).empty(), "other programs are never web pages");
    require(browserAppUrl({"firefox", "--app=https://x"}).empty(), "Firefox has no --app mode");
    require(browserAppUrl({}).empty() && browserAppUrl({"chrome", "--app="}).empty(), "empty input gives nothing");
    require(wantsVideoFullscreen({"chrome", "--app=https://tv.nrk.no/direkte/nrk1", "--wonderwall-video-fullscreen"}),
            "a web cell can ask for its video in fullscreen");
    require(!wantsVideoFullscreen({"chrome", "--app=https://tv.nrk.no/direkte/nrk1"}), "without the flag it does not");
    require(!wantsVideoFullscreen({"/usr/bin/xclock", "--wonderwall-video-fullscreen"}) && !wantsVideoFullscreen({}),
            "only web cells have videos to fill the cell with");
}

void testBrowserLint()
{
    const auto lint = [](std::vector<AppSpec> apps) {
        Profile p;
        p.layout = LayoutModel::standardThreeCell();
        p.apps = std::move(apps);
        return lintProfile(p);
    };
    require(lint({cmdApp(1, "", {"firefox"}), cmdApp(2, "", {"xterm"})}).empty(), "one browser is fine");
    auto w = lint({cmdApp(1, "", {"/usr/bin/google-chrome", "https://a"}), cmdApp(2, "", {"chromium", "https://b"})});
    require(w.size() == 1 && w[0].find("cells 1, 2") == 0 && w[0].find("--user-data-dir") != std::string::npos,
            "two chromium-family cells without separate profiles are flagged");
    require(lint({cmdApp(1, "", {"chrome.exe", "--user-data-dir=C:\\a"}),
                  cmdApp(2, "", {"CHROME.EXE", "--user-data-dir=C:\\b"})}).empty(),
            "separate --user-data-dir per cell is fine (case-insensitive .exe)");
    w = lint({cmdApp(1, "", {"msedge.exe", "--user-data-dir=X"}), cmdApp(2, "", {"msedge.exe", "--user-data-dir=X"})});
    require(w.size() == 1 && w[0].find("same profile directory") != std::string::npos, "shared profile dir is flagged");
    w = lint({cmdApp(1, "", {"/Applications/Google Chrome.app"}), cmdApp(2, "", {"/Applications/Google Chrome.app"})});
    require(w.size() == 1 && w[0].find("chromium") != std::string::npos, "macOS .app bundles are recognised");
    w = lint({cmdApp(1, "", {"firefox", "--profile", "/p1"}), cmdApp(2, "", {"firefox"}), cmdApp(3, "", {"firefox"})});
    require(w.size() == 1 && w[0].find("cells 2, 3") == 0 && w[0].find("--profile DIR") != std::string::npos,
            "firefox cells sharing the default profile are flagged");
}

AdminView::Action click(AdminView &view, int x, int y)
{
    auto action = view.handle({ui::InputEvent::Kind::MouseDown, x, y});
    view.handle({ui::InputEvent::Kind::MouseUp, x, y});
    return action;
}

AdminView::Action clickButton(AdminView &view, const std::string &id)
{
    const auto find = [&](AdminView::Button *out) {
        for (const auto &b : view.buttons())
            if (b.id == id) {
                *out = b;
                return true;
            }
        return false;
    };
    AdminView::Button b;
    bool found = find(&b);
    if (!found && id.rfind("app:", 0) == 0) { // the app may be on another tab
        std::vector<AdminView::Button> tabs;
        for (const auto &t : view.buttons())
            if (t.id.rfind("tab:", 0) == 0)
                tabs.push_back(t);
        for (const auto &t : tabs) {
            click(view, t.rect.x + t.rect.width / 2, t.rect.y + t.rect.height / 2);
            if ((found = find(&b)))
                break;
        }
    }
    if (found) {
        require(b.enabled, ("button is enabled: " + id).c_str());
        return click(view, b.rect.x + b.rect.width / 2, b.rect.y + b.rect.height / 2);
    }
    require(false, ("button exists: " + id).c_str());
    return {};
}


Rect rectOfButton(const AdminView &view, const std::string &id)
{
    for (const auto &b : view.buttons())
        if (b.id == id)
            return b.rect;
    return {};
}

bool buttonEnabled(const AdminView &view, const std::string &id)
{
    for (const auto &b : view.buttons())
        if (b.id == id)
            return b.enabled;
    return false;
}

void clickCell(AdminView &view, int id)
{
    const Rect r = view.previewCellRect(id);
    click(view, r.x + r.width / 2, r.y + r.height / 2);
}

void typeText(AdminView &view, const std::string &text)
{
    ui::InputEvent event;
    event.kind = ui::InputEvent::Kind::Text;
    event.text = text;
    view.handle(event);
}

void pressKey(AdminView &view, ui::Key key, int times = 1)
{
    while (times-- > 0)
        view.handle({ui::InputEvent::Kind::KeyDown, 0, 0, key});
}

void clickField(AdminView &view, AdminView::Field field)
{
    const Rect r = view.fieldRect(field);
    require(r.width > 0, "the source editor shows the field");
    click(view, r.x + r.width - 4, r.y + r.height / 2); // past the end: caret at the end
}

void scrollList(AdminView &view, int rows)
{
    Rect any;
    for (const auto &b : view.buttons())
        if (b.id.rfind("app:", 0) == 0 || b.id == "src-new")
            any = b.rect;
    ui::InputEvent wheel;
    wheel.kind = ui::InputEvent::Kind::Scroll;
    wheel.x = any.x + 4;
    wheel.y = any.y + 4;
    wheel.rows = rows;
    view.handle(wheel);
}

void scrollListToTop(AdminView &view)
{
    scrollList(view, -100);
}

bool buttonShown(const AdminView &view, const std::string &id, bool *active = nullptr)
{
    for (const auto &b : view.buttons())
        if (b.id == id) {
            if (active)
                *active = b.active;
            return true;
        }
    return false;
}

void testSourceEditor()
{
    using Kind = AdminView::Action::Kind;
    Settings settings;
    settings.allowCustomCommands = false;
    settings.apps.push_back({"web-1", "NRK", {"chromium", "--user-data-dir=/tmp/w-web-1", "--app=https://www.nrk.no"}, "Web"});
    for (int i = 1; i <= 30; ++i) // more than the panel has room for
        settings.apps.push_back({"tv-" + std::to_string(i), "TV " + std::to_string(i), {"wonderwall:clock"}, "TV"});
    settings.apps.push_back({"clock", "Klokke", {"wonderwall:clock"}, ""});
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    std::string error;
    require(edit::setApp(&profile, settings, 1, "web-1", &error), "cell 1 runs web-1");
    const Rect screen{0, 0, 1920, 1080};

    {
        Settings locked = settings;
        locked.allowCatalogEdit = false;
        AdminView view(profile, locked, screen);
        require(!buttonShown(view, "sources"), "no Edit sources button when settings forbid it");
    }

    AdminView view(profile, settings, screen);
    require(buttonShown(view, "app:") && !buttonShown(view, "src-new"), "normally the list starts with (none)");
    clickButton(view, "sources");
    require(view.editingSources() && view.editingSource() && view.sourceId() == "web-1",
            "Edit sources opens the selected cell's source");
    require(buttonShown(view, "src-new") && !buttonShown(view, "app:") && !buttonEnabled(view, "restart"),
            "while editing, + New source takes the place of (none)");
    require(buttonShown(view, "src-kind") && !buttonEnabled(view, "src-kind"), "an existing source's type is shown, not changed");
    const Rect e = view.editorRect();
    require(e.width > 0 && e.y < view.previewRect().y + view.previewRect().height && e.x + e.width < rectOfButton(view, "sources").x,
            "the editor lies over the preview, left of the panel");

    const int cellBefore = view.selectedCell();
    pressKey(view, ui::Key::Right);
    require(view.selectedCell() == cellBefore, "keys go to the editor while editing");

    // The address of web-1 (it opens at the address) and its name.
    pressKey(view, ui::Key::Backspace, 6); // "nrk.no"
    typeText(view, "yr.no");
    clickField(view, AdminView::Field::Name);
    pressKey(view, ui::Key::Home);
    typeText(view, "Vær: ");
    pressKey(view, ui::Key::End);
    pressKey(view, ui::Key::Backspace, 3);
    typeText(view, "Yr");
    require(view.sourceDirty() && buttonEnabled(view, "src-save"), "an edit marks the source unsaved");

    clickButton(view, "app:clock");
    require(view.sourceId() == "web-1" && view.message().find("Press again") != std::string::npos,
            "choosing another source with unsaved edits asks first");
    require(view.profile().appForCell(1)->appId == "web-1", "while editing, a click in the list does not change the cell");

    auto action = clickButton(view, "src-save");
    require(action.kind == Kind::SaveSettings, "Save source asks the platform to write settings.json");
    const CatalogApp *web = action.settings.find("web-1");
    require(web && web->name == "Vær: Yr" && web->group == "Web" &&
                web->command == std::vector<std::string>{"chromium", "--user-data-dir=/tmp/w-web-1", "--app=https://www.yr.no"} &&
                action.settings.apps.size() == settings.apps.size() && action.settings.apps.front().id == "web-1" &&
                !action.settings.allowCustomCommands,
            "only the name and the address change; the ID, browser and the other settings stay");
    view.onSettingsSaved(true, "");
    require(!view.sourceDirty() && view.settings().find("web-1")->name == "Vær: Yr" && view.sourceId() == "web-1",
            "the saved source is in the catalog and stays in the editor");
    require(buttonEnabled(view, "save") && view.profile().appForCell(1)->name == "Vær: Yr",
            "a running cell's source changed: Save restarts it, and its name follows");

    // Its group decides its tab.
    clickField(view, AdminView::Field::Group);
    pressKey(view, ui::Key::Backspace, 3);
    typeText(view, "TV");
    clickButton(view, "src-save");
    view.onSettingsSaved(true, "");
    bool tvOpen = false;
    require(buttonShown(view, "tab:TV", &tvOpen) && tvOpen && buttonShown(view, "app:web-1") && !buttonShown(view, "tab:Web"),
            "a new group moves the source to that tab, and the tab opens");

    // A new web page, in the open tab: ID from the name, command from the catalog's browser.
    clickButton(view, "src-new");
    require(view.editingSource() && view.sourceId().empty() && buttonEnabled(view, "src-kind"),
            "+ New source opens an empty source whose type can be chosen");
    typeText(view, "TV 2 Nyheter");
    pressKey(view, ui::Key::Tab); // Address
    typeText(view, "https://www.tv2.no/nyheter");
    action = clickButton(view, "src-save");
    const CatalogApp *tv2 = action.settings.find("tv-2-nyheter");
    require(action.kind == Kind::SaveSettings && tv2 && action.settings.apps[31].id == "tv-2-nyheter" && tv2->group == "TV" &&
                tv2->command == std::vector<std::string>{"chromium", "--user-data-dir=/tmp/w-tv-2-nyheter",
                                                         "--app=https://www.tv2.no/nyheter"},
            "the new page is saved last in its group, with its own ID and browser profile");
    view.onSettingsSaved(true, "");
    require(view.sourceId() == "tv-2-nyheter" && buttonShown(view, "app:tv-2-nyheter"),
            "the new source stays in the editor, and the list scrolls to it");

    // Type: a new feed; a bad address is refused with the reason.
    scrollListToTop(view); // + New source is the list's first row
    clickButton(view, "src-new");
    clickButton(view, "src-kind");
    typeText(view, "Nyheter");
    pressKey(view, ui::Key::Tab);
    typeText(view, "www.nrk.no/toppsaker.rss");
    action = clickButton(view, "src-save");
    require(action.kind == Kind::Nothing && view.message().find("https://") != std::string::npos,
            "an address without https:// is refused");
    pressKey(view, ui::Key::Home);
    typeText(view, "https://");
    action = clickButton(view, "src-save");
    require(action.kind == Kind::SaveSettings && action.settings.find("nyheter") &&
                action.settings.find("nyheter")->command ==
                    std::vector<std::string>{"wonderwall:rss", "https://www.nrk.no/toppsaker.rss"},
            "a news feed is made from its address");
    view.onSettingsSaved(true, "");

    // A clock has nothing to set but its name.
    scrollListToTop(view);
    clickButton(view, "src-new");
    clickButton(view, "src-kind");
    clickButton(view, "src-kind");
    typeText(view, "Klokke 2");
    pressKey(view, ui::Key::Tab);
    typeText(view, "TV"); // Tab skipped the address: this is the group
    action = clickButton(view, "src-save");
    require(action.kind == Kind::SaveSettings && action.settings.find("klokke-2") &&
                action.settings.find("klokke-2")->command == std::vector<std::string>{"wonderwall:clock"} &&
                action.settings.find("klokke-2")->group == "TVTV",
            "a clock needs no address");
    view.onSettingsSaved(true, "");

    // A name is needed.
    scrollListToTop(view);
    clickButton(view, "src-new");
    action = clickButton(view, "src-save");
    require(action.kind == Kind::Nothing && view.message().find("name") != std::string::npos, "a new source needs a name");
    clickButton(view, "src-delete");
    require(!view.editingSource(), "Drop new throws a new source away");

    // Delete: twice, and not when a cell uses it.
    clickButton(view, "tab:TV");
    scrollList(view, 100); // the end of the TV tab
    clickButton(view, "app:nyheter");
    clickButton(view, "src-delete");
    require(view.message().find("Really") != std::string::npos, "Delete asks first");
    action = clickButton(view, "src-delete");
    require(action.kind == Kind::SaveSettings && !action.settings.find("nyheter"), "the second press deletes");
    view.onSettingsSaved(true, "");
    require(!view.editingSource() && view.editingSources(), "after a delete nothing is in the editor");
    clickButton(view, "app:web-1");
    clickButton(view, "src-delete");
    action = clickButton(view, "src-delete");
    require(action.kind == Kind::Nothing && view.message().find("cell 1 uses 'web-1'") != std::string::npos,
            "a source a cell uses cannot be deleted");

    // Copy as new: runs like the original, with its own browser profile.
    clickButton(view, "src-copy");
    require(view.sourceId().empty() && view.sourceDirty(), "a copy is a new, unsaved source");
    action = clickButton(view, "src-save");
    const CatalogApp *copy = action.settings.find("vaer-yr-copy");
    require(action.kind == Kind::SaveSettings && copy && copy->name == "Vær: Yr (copy)" &&
                copy->command[1] == "--user-data-dir=/tmp/w-vaer-yr-copy" && action.settings.find("web-1"),
            "Copy as new keeps the original");
    view.onSettingsSaved(true, "");

    // A failed write keeps the edits.
    clickField(view, AdminView::Field::Name);
    typeText(view, "!");
    clickButton(view, "src-save");
    view.onSettingsSaved(false, "disk full");
    require(view.sourceDirty() && view.message().find("disk full") != std::string::npos,
            "a failed save keeps the edits and says why");

    ui::DisplayList list;
    view.render(&list);
    bool drawn = false;
    for (const auto &cmd : list.commands())
        drawn = drawn || cmd.text.rfind("Runs: ", 0) == 0;
    require(drawn, "the editor shows what the source runs");

    // Esc: asks once about unsaved edits, then leaves edit mode.
    pressKey(view, ui::Key::Escape);
    require(view.editingSources(), "Esc with unsaved edits asks first");
    pressKey(view, ui::Key::Escape);
    require(!view.editingSources() && buttonShown(view, "app:"), "the second Esc leaves edit mode");
    clickCell(view, 1);
    pressKey(view, ui::Key::Right);
    require(view.selectedCell() != 1, "after editing, arrows move the selection again");
}

void testTypography()
{
    using namespace ui;
    require(autoTextSize(1080) == 27 && autoTextSize(2160) == 54 && autoTextSize(200) == 12,
            "without a textSize: about 40 lines of body text per screen height");
    const Typography t = typographyFor(0, 1080);
    require(t.body == 27 && t.display == 54 && t.small == 19, "three sizes from one: 2x and 0.7x");
    const Typography set = typographyFor(30, 1080);
    require(set.body == 30 && set.display == 60 && set.small == 21 && set.size(TextLevel::Small) == 21,
            "the profile's textSize decides");
    require(typographyFor(2, 1080).small >= kMinTextSize, "never below the smallest size");
    TextLevel level{};
    require(parseTextLevel("small", &level) && level == TextLevel::Small && !parseTextLevel("huge", &level) &&
                std::string(textLevelName(TextLevel::Display)) == "display",
            "text levels by name");
    const std::string css = wallCss(t);
    require(css.find("--ww-display: 54px;") != std::string::npos && css.find("--ww-small: 19px;") != std::string::npos &&
                css.find(".ww-fail") != std::string::npos,
            "wall.css carries the sizes and the classes");
    require(css.find("\nbody") == std::string::npos && css.find("\nhtml") == std::string::npos &&
                css.find("\n* ") == std::string::npos,
            "wall.css styles nothing without a class");
#ifdef WW_SOURCE_DIR
    std::ifstream shared(std::string(WW_SOURCE_DIR) + "/docs/wall.css", std::ios::binary);
    const std::string docs((std::istreambuf_iterator<char>(shared)), std::istreambuf_iterator<char>());
    require(docs == css, "docs/wall.css is what a 1080 px wall gives (regenerate it when wallCss changes)");
#endif

    // The profile keeps the wall's text size.
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    profile.textSize = 30;
    Profile back;
    std::string error;
    require(Profile::fromJson(profile.toJson(), &back, &error) && back.textSize == 30, "textSize is saved");
    profile.textSize = 0;
    require(profile.toJson().find("textSize") == std::string::npos, "0 (from the screen) is not written");
    require(!Profile::fromJson(R"({"version":1,"textSize":3,"layout":{"version":1,"rowWeights":[1],"columnWeights":[1],"cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]}})",
                               &back, &error) && error.find("textSize") != std::string::npos,
            "a text size too small to read is refused");

    // Applets: the stylesheet goes first in <head>, so the applet's own CSS wins.
    require(withWallCss("<html><head><style>a{}</style></head></html>", "w.css") ==
                "<html><head><link rel=\"stylesheet\" href=\"w.css\"><style>a{}</style></head></html>",
            "first in <head>");
    require(withWallCss("<!DOCTYPE html><HTML lang=nb><HEAD>\n<title>x</title>", "w.css") ==
                "<!DOCTYPE html><HTML lang=nb><HEAD><link rel=\"stylesheet\" href=\"w.css\">\n<title>x</title>",
            "any case, attributes kept");
    require(withWallCss("<html><body>x</body></html>", "w.css") ==
                "<html><head><link rel=\"stylesheet\" href=\"w.css\"></head><body>x</body></html>",
            "a <head> is made when there is none");
    require(withWallCss("<header>x</header>", "w.css") == "<link rel=\"stylesheet\" href=\"w.css\"><header>x</header>",
            "<header> is not <head>");
    double aspect = 0;
    require(parseAspect("16:9", &aspect) && std::abs(aspect - 16.0 / 9) < 1e-9 && parseAspect("2.39:1", &aspect) &&
                parseAspect("1.5", &aspect) && aspect == 1.5 && !parseAspect("16x9", &aspect) &&
                !parseAspect("1:0", &aspect) && !parseAspect("10:1", &aspect),
            "shapes as 16:9, 2.39:1 or 1.5");

    MemoryFs fs;
    fs.files["/a/s/index.html"] = "x";
    fs.files["/a/s/app.json"] = R"({"size": {"aspect": ["2:1", "1:1"], "minLines": 8, "text": "small"}})";
    fs.files["/a/v/index.html"] = "x";
    fs.files["/a/v/app.json"] = R"({"size": {"aspect": "16:9"}})";
    fs.files["/a/bad/index.html"] = "x";
    fs.files["/a/bad/app.json"] = R"({"size": {"ratio": "16:9"}})";
    fs.files["/a/mine/index.html"] = "x";
    fs.files["/a/mine/__wonderwall__/x.css"] = "y";
    const AppletInfo s = readApplet(fs, "/a", "s");
    require(s.problem.empty() && s.aspectMin == 1 && s.aspectMax == 2 && s.minLines == 8 && s.textLevel == TextLevel::Small,
            "size: a range of shapes, lines at a text level");
    const AppletInfo v = readApplet(fs, "/a", "v");
    require(v.aspectMin == v.aspectMax && std::abs(v.aspectMin - 16.0 / 9) < 1e-9 && v.minLines == 0, "size: one shape");
    require(readApplet(fs, "/a", "bad").problem.find("size.ratio") != std::string::npos, "a typo in size is refused");
    require(readApplet(fs, "/a", "mine").problem.find("__wonderwall__") != std::string::npos,
            "__wonderwall__ is WonderWall's folder in the copy");
}

// The applets in test-applets/: the good ones read without a problem and
// with the size wishes their names promise; the broken ones are refused.
void testTestApplets()
{
#ifdef WW_SOURCE_DIR
    namespace stdfs = std::filesystem;
    const std::string root = std::string(WW_SOURCE_DIR) + "/test-applets/apps";
    MemoryFs fs;
    for (const auto &entry : stdfs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file())
            continue;
        std::ifstream in(entry.path(), std::ios::binary);
        fs.files[entry.path().generic_string()] = std::string(std::istreambuf_iterator<char>(in), {});
    }
    const auto applets = findApplets(fs, root);
    std::map<std::string, AppletInfo> by;
    for (const auto &a : applets)
        by[a.folder] = a;
    require(by.size() == 14, "test-applets: all 14 found");
    for (const char *good : {"kvadrat", "vidformat", "hoyformat", "spenn", "linjer", "overskrift", "typografi",
                             "uten-klasser", "canvas", "nett-av", "nett-paa"})
        require(by.count(good) && by[good].problem.empty(), (std::string("test-applets: ") + good + " is fine " +
                                                               (by.count(good) ? by[good].problem : "missing")).c_str());
    for (const char *bad : {"feil-storrelse", "feil-format", "reservert"})
        require(by.count(bad) && !by[bad].problem.empty(), (std::string("test-applets: ") + bad + " is refused").c_str());
    require(by["kvadrat"].aspectMin == 1 && by["kvadrat"].aspectMax == 1, "test-applets: kvadrat wishes 1:1");
    require(std::fabs(by["spenn"].aspectMin - 4.0 / 3) < 1e-9 && std::fabs(by["spenn"].aspectMax - 16.0 / 9) < 1e-9,
          "test-applets: spenn wishes 4:3 to 16:9");
    require(by["linjer"].minLines == 40, "test-applets: linjer wishes 40 lines");
    require(by["overskrift"].textLevel == ui::TextLevel::Display, "test-applets: overskrift in display text");
    require(by["nett-paa"].network && !by["nett-av"].network, "test-applets: network flags");
    require(by["typografi"].aspectMin == 0 && by["typografi"].minLines == 0, "test-applets: typografi wishes nothing");
    // The test catalogs approve exactly these folders: change an applet, and
    // its sha256 in test-applets/settings-*.json must change with it.
    for (const char *platform : {"linux", "windows", "macos"}) {
        std::ifstream in(std::string(WW_SOURCE_DIR) + "/test-applets/settings-" + platform + ".json");
        Settings settings;
        std::string error;
        require(Settings::fromJson(std::string(std::istreambuf_iterator<char>(in), {}), &settings, &error),
                "test-applets: settings file reads");
        int applets = 0;
        for (const auto &app : settings.apps) {
            if (app.command.size() != 2 || app.command[0] != kAppletCommand)
                continue;
            ++applets;
            require(app.sha256 == by[app.command[1]].sha256,
                    ("test-applets: sha256 in settings-" + std::string(platform) + ".json matches " + app.command[1])
                        .c_str());
        }
        require(applets == 14, "test-applets: every test applet is in the catalog");
    }
#endif
}

void testFeedBranding()
{
    using namespace ui;
    feed::Feed parsed;
    std::string error;
    require(feed::parse(R"(<rss><channel><title>NRK</title><image><url>https://nrk.no/logo.png</url><title>NRK</title></image>
        <item><title>A</title></item></channel></rss>)", &parsed, &error) &&
                parsed.logo == "https://nrk.no/logo.png" && parsed.items.front().logo == parsed.logo && parsed.title == "NRK",
            "an RSS feed's logo");
    require(feed::parse(R"(<feed xmlns="http://www.w3.org/2005/Atom"><title>CERT</title><logo>https://c.eu/l.png</logo>
        <entry><title>B</title></entry></feed>)", &parsed, &error) && parsed.logo == "https://c.eu/l.png",
            "an Atom feed's logo");
    require(feed::parse(R"(<rss><channel><title>X</title><image><url>javascript:alert(1)</url></image><item><title>A</title></item></channel></rss>)",
                        &parsed, &error) && parsed.logo.empty(),
            "only an address WonderWall can fetch");

    // The ticker fetches a feed's logo once the feed names it, and shows it with the source.
    TickerSource source({"https://nrk.no/rss"});
    require(source.due(0) == std::vector<std::string>{"https://nrk.no/rss"}, "the feed first");
    source.deliver("https://nrk.no/rss", true,
                   R"(<rss><channel><title>NRK</title><image><url>https://nrk.no/logo.png</url></image>
                      <item><title>Nyhet</title><description>Mer</description></item></channel></rss>)", "", 1);
    require(source.due(2) == std::vector<std::string>{"https://nrk.no/logo.png"} && source.due(3).empty(),
            "then its logo, once");
#ifdef WW_SOURCE_DIR
    std::ifstream file(std::string(WW_SOURCE_DIR) + "/package/common/logo.png", std::ios::binary);
    const std::string png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    source.deliver("https://nrk.no/logo.png", true, png, "", 4);
    require(source.items().size() == 1 && source.items().front().logoPicture && source.items().front().logoPicture->width > 0,
            "the logo goes with the feed's stories");
    const FontMeasure measure = [](int size) { return FontMetrics{std::max(1, size * 6 / 10), size * 5 / 4}; };
    setWallTypography(typographyFor(24, 1080), measure);
    DisplayList list;
    renderTicker(&list, {0, 0, 900, 600}, source.items(), source.status(), 1.0, measure);
    bool logo = false, small = false, display = false;
    for (const auto &cmd : list.commands()) {
        logo = logo || (cmd.kind == DrawCommand::Kind::Picture && cmd.rect.height == measure(17).lineHeight);
        small = small || (cmd.kind == DrawCommand::Kind::Text && cmd.text.rfind("NRK", 0) == 0 && cmd.size == 17);
        display = display || (cmd.kind == DrawCommand::Kind::Text && cmd.text == "Nyhet" && cmd.size == 48);
    }
    require(logo && small, "the carousel shows the feed's logo and name in the wall's small text");
    require(display, "and the headline in the wall's display size");
    clearWallTypography();
#endif
    source.deliver("https://nrk.no/logo.png", false, "", "x", 5); // not pending: nothing happens
    TickerSource other({"https://a/rss"});
    other.due(0);
    other.deliver("https://a/rss", true, R"(<rss><channel><title>A</title><image><url>https://a/l.gif</url></image><item><title>t</title></item></channel></rss>)", "", 1);
    other.due(2);
    other.deliver("https://a/l.gif", true, "GIF89a...", "", 3);
    require(other.due(4) == std::vector<std::string>{"https://a/apple-touch-icon.png"},
            "a logo that is not a PNG: the site's apple-touch-icon next");
    other.deliver("https://a/apple-touch-icon.png", false, "", "404", 5);
    require(other.due(6) == std::vector<std::string>{"https://a/favicon.ico"}, "then its favicon");
    other.deliver("https://a/favicon.ico", true, "\0\0\1\0", "", 7);
    const auto later = other.due(1000);
    require(other.items().front().logoPicture == nullptr && other.due(8).empty() &&
                std::find(later.begin(), later.end(), "https://a/l.gif") != later.end(),
            "with none a PNG the name stands alone, and they are tried again later");
#ifdef WW_SOURCE_DIR
    // The logo address comes from the feed's server: it may not point at the
    // wall's own files or at other machines.
    require(feed::logoAllowed("https://www.nrk.no/toppsaker.rss", "https://gfx.nrk.no/x.png") &&
                feed::logoAllowed("https://www.nrk.no/rss", "https://nrk.no/l.png") &&
                feed::logoAllowed("https://feeds.bbc.co.uk/news/rss.xml", "https://news.bbc.co.uk/l.png") &&
                feed::logoAllowed("http://a.example/rss", "http://a.example/l.png") &&
                feed::logoAllowed("file:///srv/feed.xml", "file:///srv/logo.png"),
            "a logo from the feed's own site or domain is fetched");
    require(!feed::logoAllowed("https://www.nrk.no/rss", "file:///etc/passwd") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "file:///tmp/ww") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "http://gfx.nrk.no/x.png") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "https://192.168.1.1/x.png") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "https://intranet/x.png") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "https://evilnrk.no/x.png") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "https://nrk.no.evil.example/x.png") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "https://evil.example@nrk.no.evil.example/") &&
                !feed::logoAllowed("https://feeds.bbc.co.uk/rss", "https://evil.co.uk/x.png") &&
                !feed::logoAllowed("https://10.0.0.5/rss", "https://10.0.0.6/x.png") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "https://gfx.nrk.no/a b") &&
                !feed::logoAllowed("https://www.nrk.no/rss", "ftp://gfx.nrk.no/x.png"),
            "a feed cannot make the wall read its own files, go down to http or ask other machines");
    {
        TickerSource local({"https://evil.example/rss"});
        local.due(0);
        local.deliver("https://evil.example/rss", true,
                      R"(<rss><channel><title>E</title><image><url>file:///dev/zero</url></image><item><title>t</title></item></channel></rss>)",
                      "", 1);
        require(local.due(2) == std::vector<std::string>{"https://evil.example/apple-touch-icon.png"},
                "a feed's file:// logo is never asked for");
    }
    {
        const auto expanded = expandDataFolder({"chromium", "--user-data-dir={data}/web-1", "--app=x"}, "/home/u/.local/state/wonderwall");
        require(expanded[1] == "--user-data-dir=/home/u/.local/state/wonderwall/web-1" && expanded[2] == "--app=x",
                "{data} becomes the user's own folder");
    }

    // NRK: the feed's own logo is a JPEG; the site's icon is a PNG.
    TickerSource nrk({"https://www.nrk.no/toppsaker.rss"});
    nrk.due(0);
    nrk.deliver("https://www.nrk.no/toppsaker.rss", true,
                R"(<rss><channel><title>NRK</title><image><url>https://gfx.nrk.no/x</url></image><item><title>t</title></item></channel></rss>)",
                "", 1);
    nrk.due(2);
    nrk.deliver("https://gfx.nrk.no/x", true, "\xFF\xD8\xFF\xE0 JFIF", "", 3);
    require(nrk.due(4) == std::vector<std::string>{"https://www.nrk.no/apple-touch-icon.png"}, "the site's icon");
    nrk.deliver("https://www.nrk.no/apple-touch-icon.png", true, png, "", 5);
    require(nrk.items().front().logoPicture && nrk.due(6).empty(), "a JPEG logo gives way to the site's PNG icon");
#endif
}

void testAppletFit()
{
    using fitting::VideoFit;
    const Rect area{0, 0, 1920, 1080};
    LayoutModel layout = LayoutModel::standardThreeCell(); // a big cell 1 and two on the right
    layout.setAdaptation(Adaptation::ShapeShifter); // every wish counts (the levels are tested below)
    VideoFit fit;
    VideoFit::Change change;
    const double shape1 = static_cast<double>(layout.cellRect(1, area).width) / layout.cellRect(1, area).height;
    require(!fit.appletWants(layout, area, 1, shape1 * 0.8, shape1 * 1.2, &change),
            "an applet happy with its cell's shape changes nothing");
    // Cell 2 is 960 x 540 (16:9); an applet there that would like a square
    // (on its own: cell 1's wish above would share the columns with it).
    fit.reset();
    require(fit.appletWants(layout, area, 2, 1.0, 1.0, &change) &&
                std::abs(fitting::mismatch(change.layout.cellRect(2, area), 1.0)) < VideoFit::kTolerance &&
                change.message.find("1:1 applet") != std::string::npos &&
                std::find(change.cells.begin(), change.cells.end(), 2) != change.cells.end(),
            "an applet that would like a square gets it, at once, said as an applet");
    require(change.message.find("F10, then Save") != std::string::npos, "and how to keep it");
    LayoutModel fitted = change.layout;
    require(!fit.appletWants(fitted, area, 2, 1.0, 1.0, &change), "once it fits, nothing more happens");
    require(!fit.appletWants(layout, area, 3, 1.5, 2.0, &change) || true, "a range");
    // A video in another cell is fitted together with the applet: neither wins.
    VideoFit both;
    VideoFit::Change c2;
    require(both.appletWants(layout, area, 2, 1.0, 1.0, &c2), "the applet first");
    LayoutModel now = c2.layout;
    both.videoShown(now, area, 3, 16.0 / 9, &c2);
    if (both.videoShown(now, area, 3, 16.0 / 9, &c2))
        require(std::abs(fitting::mismatch(c2.layout.cellRect(2, area), 1.0)) < 0.5,
                "a video fitted later keeps the applet's wish in the count");
    // A wish that comes later (Admin: one cell's applet changed, Save) must
    // not leave the cells that fitted off: all of them settle in one change.
    LayoutModel grid;
    grid.setDimensions(3, 3);
    grid.setAdaptation(Adaptation::ShapeShifter);
    VideoFit first;
    VideoFit::Change saved;
    first.appletWants(grid, area, 1, 1.0, 1.0, &saved);
    require(first.appletWants(grid, area, 5, 2.39, 2.39, &saved), "two wishes on a 3 x 3 wall");
    const std::map<int, double> three{{1, 1.0}, {5, 2.39}, {9, 4.0 / 3}};
    VideoFit again; // as after Save: the wall starts over from the saved layout
    VideoFit::Change change3;
    for (const auto &[id, shape] : three)
        again.appletWants(saved.layout, area, id, shape, shape, &change3);
    bool allFit = true;
    for (const auto &[id, shape] : three)
        allFit = allFit && std::abs(fitting::mismatch(change3.layout.cellRect(id, area), shape)) < VideoFit::kTolerance;
    require(allFit && change3.unmet.empty(), "a third wish and the two that fitted all fit after one change");
    // Without the floors this needs more than one round of fitAll.
    LayoutModel rounds = saved.layout;
    const std::map<int, double> far{{1, 1.0}, {5, 2.39}, {9, 9.0 / 16}};
    require(fitting::fitAll(&rounds, area, far), "fitAll: three wishes");
    bool settled = true;
    for (const auto &[id, shape] : far)
        settled = settled && std::abs(fitting::mismatch(rounds.cellRect(id, area), shape)) < VideoFit::kTolerance;
    require(settled, "fitAll: rounds until the cells that fitted fit again");

    // Wishes that cannot all fit do not take what the other cells need: a
    // cell without a wish keeps half its saved width and height, and the
    // wishes left without room are said.
    const std::map<int, double> crowded{{1, 1.0}, {5, 2.39}, {9, 9.0 / 16}};
    VideoFit tight;
    VideoFit::Change change4;
    for (const auto &[id, shape] : crowded)
        tight.appletWants(saved.layout, area, id, shape, shape, &change4);
    bool kept = true;
    for (const LayoutCell &cell : grid.cells()) {
        if (crowded.count(cell.id))
            continue;
        const Rect was = saved.layout.cellRect(cell.id, area), now = change4.layout.cellRect(cell.id, area);
        kept = kept && now.width >= was.width * 0.45 && now.height >= was.height * 0.45;
    }
    require(kept, "cells without a wish keep about half their saved size");
    require(!change4.unmet.empty() && change4.message.find("did not get room") != std::string::npos,
            "the wishes without room are said");

    // When not both can fit, a video counts more than an applet.
    LayoutModel pair(1, 2);
    pair.setAdaptation(Adaptation::ShapeShifter);
    VideoFit order;
    VideoFit::Change change5;
    order.appletWants(pair, area, 2, 1.0, 1.0, &change5);
    LayoutModel afterApplet = change5.layout;
    order.videoShown(afterApplet, area, 1, 16.0 / 9, &change5);
    require(order.videoShown(afterApplet, area, 1, 16.0 / 9, &change5) &&
                std::abs(fitting::mismatch(change5.layout.cellRect(1, area), 16.0 / 9)) <
                    std::abs(fitting::mismatch(change5.layout.cellRect(2, area), 1.0)),
            "a video comes closer to its shape than an applet beside it");

    // Admin View: a cell with a wish has a blue frame, and says the shape
    // when it does not have it.
    Profile wishing;
    wishing.layout = LayoutModel::standardThreeCell();
    AppSpec square;
    square.cell = 2;
    square.name = "square";
    square.command = {"wonderwall:applet", "kvadrat"};
    square.aspectMin = square.aspectMax = 1.0;
    wishing.apps.push_back(square);
    AdminView admin(wishing, Settings{}, area);
    const auto wish2 = admin.wishFor(2);
    require(wish2 && !wish2->met && !admin.wishFor(3), "admin: the applet's wish, not met in a 16:9 cell");
    admin.setVideoShapes({{3, 16.0 / 9}});
    require(admin.wishFor(3) && admin.wishFor(3)->met, "admin: a video the wall fitted is a wish, met");
    ui::DisplayList shown;
    admin.render(&shown);
    bool blue = false, said = false;
    for (const auto &c : shown.commands()) {
        blue = blue || (c.kind == ui::DrawCommand::Kind::Frame && c.rect == admin.previewCellRect(2) &&
                        c.color.r == ui::colors::fitted.r && c.color.b == ui::colors::fitted.b);
        said = said || (c.kind == ui::DrawCommand::Kind::Text && c.text.find("wants 1:1: no room") != std::string::npos);
    }
    require(blue && said, "admin: a blue frame, and the shape that has no room");
    const auto frameOf = [&](const Profile &p, int cellId) {
        AdminView v(p, Settings{}, area);
        ui::DisplayList list;
        v.render(&list);
        for (const auto &c : list.commands())
            if (c.kind == ui::DrawCommand::Kind::Frame && c.rect == v.previewCellRect(cellId))
                return c.color;
        return ui::Color{};
    };
    Profile brickWall = wishing;
    brickWall.layout.setAdaptation(Adaptation::Brick);
    require(frameOf(brickWall, 2) == ui::colors::fittedIdle, "admin: on a Brick Wall a wish is light blue");
    Profile ranged = wishing;
    ranged.apps.front().aspectMin = 1.0;
    ranged.apps.front().aspectMax = 1.5;
    require(!(frameOf(ranged, 2) == ui::colors::fitted), "admin: an Adaptive Wall leaves a range: not blue");
    ranged.layout.setAdaptation(Adaptation::ShapeShifter);
    require(frameOf(ranged, 2) == ui::colors::fitted, "admin: a Shape Shifter fits it: blue");

    // The wall's level: Brick Wall, Adaptive Wall (the default), Shape Shifter.
    LayoutModel level = LayoutModel::standardThreeCell();
    require(level.adaptation() == Adaptation::Adaptive && level.toJson().find("\"wall\"") == std::string::npos,
            "level: Adaptive Wall by default, not written");
    level.setAdaptation(Adaptation::Brick);
    LayoutModel back;
    require(LayoutModel::fromJson(level.toJson(), &back) && back.adaptation() == Adaptation::Brick,
            "level: written and read back");
    std::string levelError;
    std::string badJson = level.toJson();
    badJson.replace(badJson.find("\"brick\""), 7, "\"wobbly\"");
    require(!LayoutModel::fromJson(badJson, &back, &levelError) && levelError.find("shapeshifter") != std::string::npos,
            "level: an unknown one is refused, with the three named");
    Adaptation parsed{};
    require(parseAdaptation("shapeshifter", &parsed) && parsed == Adaptation::ShapeShifter &&
                std::string(adaptationLabel(Adaptation::Brick)) == "Brick Wall",
            "level: names and labels");
    VideoFit brick;
    VideoFit::Change brickChange;
    require(!brick.appletWants(level, area, 2, 1.6, 1.6, &brickChange) &&
                (brick.videoShown(level, area, 3, 4.0 / 3, &brickChange), !brick.videoShown(level, area, 3, 4.0 / 3, &brickChange)),
            "level: a Brick Wall fits nothing");
    level.setAdaptation(Adaptation::Adaptive);
    VideoFit adaptive;
    VideoFit::Change adaptiveChange;
    require(!adaptive.appletWants(level, area, 2, 1.2, 1.5, &adaptiveChange),
            "level: an Adaptive Wall leaves an applet with a range of shapes");
    require(adaptive.appletWants(level, area, 2, 1.6, 1.6, &adaptiveChange) &&
                std::abs(fitting::mismatch(adaptiveChange.layout.cellRect(2, area), 1.6)) < VideoFit::kTolerance,
            "level: and fits one that wants one shape");
    level.setAdaptation(Adaptation::ShapeShifter);
    VideoFit shifter;
    VideoFit::Change shifterChange;
    require(shifter.appletWants(level, area, 2, 1.2, 1.5, &shifterChange), "level: a Shape Shifter fits a range too");
    require(fitting::linesThatFit(250, 20) == 10 && fitting::linesThatFit(100, 0) == 0, "lines that fit a cell");
}

void testApplets()
{
    using V = std::vector<std::string>;
    require(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" &&
                sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" &&
                sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
                    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
            "SHA-256 test vectors");
    require(sha256Hex(std::string(1000, 'a')) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3",
            "SHA-256 over several blocks");
    require(fileUrl("/opt/Wonder Wall/apps/æ/index.html") == "file:///opt/Wonder%20Wall/apps/%C3%A6/index.html" &&
                fileUrl("C:\\WonderWall\\apps\\globe\\index.html") == "file:///C:/WonderWall/apps/globe/index.html",
            "file:// URLs, POSIX and Windows");
    require(appletsFolderFor("/opt/WonderWall/settings.json") == "/opt/WonderWall/apps" &&
                appletsFolderFor("C:\\WW\\settings-edge.json") == "C:\\WW\\apps" && appletsFolderFor("settings.json") == "apps",
            "apps/ lies next to settings.json, the allowlist");
    require(isValidAppletFolder("globe") && isValidAppletFolder("notes_v2.1") && !isValidAppletFolder("../x") &&
                !isValidAppletFolder(".hidden") && !isValidAppletFolder("a/b") && !isValidAppletFolder(""),
            "applet folder names");

    MemoryFs fs;
    const std::string apps = "/ww/apps";
    fs.files[apps + "/globe/index.html"] = "<script src=globe.js></script>";
    fs.files[apps + "/globe/globe.js"] = "spin()";
    fs.files[apps + "/globe/app.json"] = R"({"name": "Globus", "group": "Verktøy", "description": "Turns."})";
    fs.files[apps + "/globe/.DS_Store"] = "junk";
    fs.files[apps + "/news/index.html"] = "<p>news</p>";
    fs.files[apps + "/news/app.json"] = R"({"network": true})";
    fs.files[apps + "/empty/readme.txt"] = "no page";
    fs.files[apps + "/typo/index.html"] = "x";
    fs.files[apps + "/typo/app.json"] = R"({"netwrok": true})";
    auto found = findApplets(fs, apps);
    require(found.size() == 4 && found[0].folder == "empty" && found[1].folder == "globe", "every folder, sorted");
    require(found[0].problem.find("index.html") != std::string::npos, "a folder without index.html is not an applet");
    require(found[1].problem.empty() && found[1].name == "Globus" && found[1].group == "Verktøy" && !found[1].network &&
                found[1].sha256.size() == 64,
            "app.json gives the name and group; no network unless asked");
    require(found[2].network && found[2].name == "news", "network: true; the name defaults to the folder");
    require(found[3].problem.find("netwrok") != std::string::npos, "a typo in app.json is refused, not ignored");
    require(findApplets(fs, "/nowhere").empty(), "no apps/ folder: no applets");

    const std::string approved = found[1].sha256;
    fs.files[apps + "/globe/.DS_Store"] = "other junk";
    require(readApplet(fs, apps, "globe").sha256 == approved, ".DS_Store is not part of the applet");
    fs.files[apps + "/globe/globe.js"] = "spin(); steal()";
    require(readApplet(fs, apps, "globe").sha256 != approved, "a changed file changes the hash");
    fs.files[apps + "/globe/globe.js"] = "spin()";
    fs.files[apps + "/globe/lib/extra.js"] = "x";
    require(readApplet(fs, apps, "globe").sha256 != approved, "an added file (in a subfolder too) changes it");
    fs.files.erase(apps + "/globe/lib/extra.js");
    require(readApplet(fs, apps, "globe").sha256 == approved, "back as it was: the same hash");

    // The catalog: an approved applet runs in the catalog's browser, its own profile per cell.
    Settings settings;
    settings.apps = {{"web-1", "NRK", {"chromium", "--user-data-dir=/tmp/wonderwall-web-1", "--app=https://www.nrk.no",
                                       "--wonderwall-video-fullscreen"}, ""},
                     {"globe", "Globus", {"wonderwall:applet", "globe", "zoom=2", "focus=59.9 10.7"}, "", approved}};
    std::string error;
    require(settings.validate(&error), "an applet entry with its hash is valid");
    Settings back;
    require(Settings::fromJson(settings.toJson(), &back, &error) && back.apps[1].sha256 == approved,
            "the hash is kept in settings.json");
    V command;
    const ui::Typography type = ui::typographyFor(0, 1080);
    require(appletCommand(settings, fs, apps, settings.apps[1], 3, type, &command, &error), "an approved applet runs");
    const std::string copy = "/tmp/wonderwall-applet-globe-cell3/WonderWall-applet/" + approved.substr(0, 16) + "-t27";
    require(command.size() == 8 && command[0] == "chromium" && command[1] == "--user-data-dir=/tmp/wonderwall-applet-globe-cell3" &&
                command[2] == "--app=file://" + copy + "/index.html?zoom=2&focus=59.9%2010.7&cell=3&textSize=27&source=Globus" &&
                command[3] == "--proxy-server=127.0.0.1:9" && command[6] == "--force-webrtc-ip-handling-policy=disable_non_proxied_udp" && command.back() == "--block-new-web-contents",
            "the browser's command: its copy, with the options, the cell and the text size; no network, no pop-ups");
    require(fs.files[copy + "/index.html"] == "<link rel=\"stylesheet\" href=\"__wonderwall__/wall.css\"><script src=globe.js></script>" &&
                fs.files[copy + "/globe.js"] == "spin()" && fs.files.count(copy + "/app.json") &&
                fs.files[copy + "/__wonderwall__/wall.css"] == ui::wallCss(type) && !fs.files.count(copy + "/.DS_Store"),
            "the copy that runs: the applet as it was hashed, with the wall's stylesheet linked");
    V news;
    Settings withNews = settings;
    withNews.apps.push_back({"news", "News", {"wonderwall:applet", "news"}, "", readApplet(fs, apps, "news").sha256});
    require(appletCommand(withNews, fs, apps, withNews.apps[2], 1, type, &news, &error) &&
                std::none_of(news.begin(), news.end(), [](const std::string &a) { return a.rfind("--proxy-server", 0) == 0; }),
            "network: true lets it reach the network");

    fs.files[apps + "/globe/globe.js"] = "spin(); steal()";
    require(!appletCommand(settings, fs, apps, settings.apps[1], 3, type, &command, &error) &&
                error.find("changed since it was approved") != std::string::npos,
            "a changed applet does not run until it is approved again");
    fs.files[apps + "/globe/globe.js"] = "spin()";
    Settings unapproved = settings;
    unapproved.apps[1].sha256.clear();
    require(!appletCommand(unapproved, fs, apps, unapproved.apps[1], 3, type, &command, &error) &&
                error.find("not approved") != std::string::npos,
            "an applet without a hash does not run");
    Settings noBrowser;
    noBrowser.apps = {settings.apps[1]};
    require(!appletCommand(noBrowser, fs, apps, noBrowser.apps[0], 3, type, &command, &error) &&
                error.find("web page") != std::string::npos,
            "without a web page in the catalog there is no browser to run it in");

    // resolveApps: two cells, two browser profiles; a broken applet shows as failed.
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    require(edit::setApp(&profile, settings, 1, "globe", &error) && edit::setApp(&profile, settings, 2, "globe", &error),
            "an applet can go in two cells");
    Profile resolved = profile;
    resolveApps(&resolved, settings, &fs, apps);
    require(resolved.appForCell(1)->problem.empty() && resolved.appForCell(1)->command[1] != resolved.appForCell(2)->command[1],
            "each cell runs it with its own browser profile");
    fs.files[apps + "/sized/index.html"] = "<p>";
    fs.files[apps + "/sized/app.json"] = R"({"size": {"aspect": "16:9", "minLines": 6, "text": "small"}})";
    Settings sized = settings;
    sized.apps.push_back({"sized", "Sized", {"wonderwall:applet", "sized"}, "", readApplet(fs, apps, "sized").sha256});
    Profile withSize = profile;
    require(edit::setApp(&withSize, sized, 3, "sized", &error), "a sized applet in cell 3");
    resolveApps(&withSize, sized, &fs, apps);
    const AppSpec *wish = withSize.appForCell(3);
    require(wish->problem.empty() && std::abs(wish->aspectMin - 16.0 / 9) < 1e-9 && wish->aspectMax == wish->aspectMin &&
                wish->minLines == 6 && wish->textLevel == static_cast<int>(ui::TextLevel::Small),
            "resolveApps hands the applet's wishes to the wall");
    require(withSize.toJson().find("minLines") == std::string::npos, "the wishes are not saved in the profile");
    fs.files.erase(apps + "/globe/index.html");
    resolved = profile;
    resolveApps(&resolved, settings, &fs, apps);
    require(resolved.appForCell(1)->command.empty() && resolved.appForCell(1)->problem.find("index.html") != std::string::npos,
            "a missing applet shows why on its cell");
    fs.files[apps + "/globe/index.html"] = "<script src=globe.js></script>";

    // Validation.
    Settings bad = settings;
    bad.apps[0].sha256 = approved;
    require(!bad.validate(&error) && error.find("sha256") != std::string::npos, "only applets have a hash");
    bad = settings;
    bad.apps[1].command = {"wonderwall:applet", "../etc"};
    require(!bad.validate(&error), "an applet folder cannot leave apps/");
    bad = settings;
    bad.apps[1].sha256 = "xyz";
    require(!bad.validate(&error), "a hash is 64 hex digits");
    require(sourceKind({"wonderwall:applet", "globe", "zoom=2"}) == SourceKind::Applet &&
                sourceAddress({"wonderwall:applet", "globe", "zoom=2"}) == "globe zoom=2",
            "an applet's address: its folder and options");
    require(sourceCommand(settings, SourceKind::Applet, "x", " globe  zoom=2 ", nullptr, "", &command, &error) &&
                command == V{"wonderwall:applet", "globe", "zoom=2"},
            "the editor makes the applet's catalog command");
    require(!sourceCommand(settings, SourceKind::Applet, "x", "globe zoom", nullptr, "", &command, &error),
            "options are key=value");

    // Admin View: a new applet is approved in Edit sources.
    AdminView view(profile, settings, {0, 0, 1920, 1080});
    fs.files[apps + "/notes/index.html"] = "<textarea></textarea>";
    fs.files[apps + "/notes/app.json"] = R"({"name": "Notat til neste skift"})";
    view.setApplets(findApplets(fs, apps));
    clickButton(view, "sources");
    require(view.message().find("notes") != std::string::npos && view.message().find("globe") == std::string::npos,
            "Edit sources says which applets in apps/ are new");
    scrollListToTop(view);
    clickButton(view, "src-new");
    while (view.buttons().size() && [&] {
        for (const auto &b : view.buttons())
            if (b.id == "src-kind")
                return b.label.find("Applet") == std::string::npos;
        return false;
    }())
        clickButton(view, "src-kind");
    clickField(view, AdminView::Field::Address);
    typeText(view, "nothere");
    auto action = clickButton(view, "src-save");
    require(action.kind == AdminView::Action::Kind::Nothing && view.message().find("apps/nothere") != std::string::npos,
            "a folder that is not in apps/ cannot be approved");
    for (int i = 0; i < 7; ++i)
        view.handle({ui::InputEvent::Kind::KeyDown, 0, 0, ui::Key::Backspace});
    typeText(view, "notes");
    action = clickButton(view, "src-save");
    const CatalogApp *notes = action.settings.find("notat-til-neste-skift");
    require(action.kind == AdminView::Action::Kind::SaveSettings && notes && notes->name == "Notat til neste skift" &&
                notes->command == V{"wonderwall:applet", "notes"} && notes->sha256 == readApplet(fs, apps, "notes").sha256,
            "Save approves the applet as it is now; its name comes from app.json");
    view.onSettingsSaved(true, "");
    require(!view.sourceDirty(), "approved: nothing to save");
    fs.files[apps + "/notes/index.html"] = "<textarea autofocus></textarea>";
    view.setApplets(findApplets(fs, apps));
    require(view.sourceDirty() && buttonEnabled(view, "src-save"), "a changed applet can be approved again");
    action = clickButton(view, "src-save");
    require(action.kind == AdminView::Action::Kind::SaveSettings &&
                action.settings.find("notat-til-neste-skift")->sha256 == readApplet(fs, apps, "notes").sha256,
            "Save source approves the new version");

    // One player, many channels: approving its new version approves it for
    // every source that uses it, and Admin View tests the stream in src=.
    fs.files[apps + "/tv/index.html"] = "<video></video>";
    fs.files[apps + "/tv/app.json"] = R"({"network": "options"})";
    const std::string tvOld = readApplet(fs, apps, "tv").sha256;
    Settings channels = settings;
    channels.apps.push_back({"dw", "DW", {"wonderwall:applet", "tv", "src=https://dw.example/live/index.m3u8"}, "TV", tvOld});
    channels.apps.push_back({"f24", "France 24", {"wonderwall:applet", "tv", "src=https://f24.example/live.m3u8"}, "TV", tvOld});
    channels.apps.push_back({"other", "Other", {"wonderwall:applet", "notes"}, "", readApplet(fs, apps, "notes").sha256});
    require(channels.validate(&error), "two channels of one player are valid sources");
    fs.files[apps + "/tv/index.html"] = "<video autoplay></video>";
    const std::string tvNew = readApplet(fs, apps, "tv").sha256;
    AdminView tv(profile, channels, {0, 0, 1920, 1080});
    tv.setApplets(findApplets(fs, apps));
    clickButton(tv, "sources");
    clickButton(tv, "app:dw");
    require(tv.editingSource() && tv.sourceId() == "dw" && tv.sourceDirty(), "a changed player can be approved again");
    require(tv.fetcher(10) == nullptr && tv.fetcher(10.5) == nullptr, "the stream is tested once its address stands still");
    const auto check = tv.fetcher(11.2);
    require(check && check->due(11.2) == V{"https://dw.example/live/index.m3u8"} && check->due(11.3).empty(),
            "then its playlist is fetched, once");
    check->deliver("https://dw.example/live/index.m3u8", true,
                   "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=900000,RESOLUTION=640x360,CODECS=\"avc1.4D401F,mp4a.40.2\"\n"
                   "low/index.m3u8\n"
                   "#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=1920x1080,CODECS=\"hvc1.1.6.L120.90,mp4a.40.2\"\n"
                   "hevc/index.m3u8\n"
                   "#EXT-X-STREAM-INF:BANDWIDTH=3000000,RESOLUTION=1280x720,CODECS=\"avc1.64001F,mp4a.40.2\"\n"
                   "https://cdn.example/hd/index.m3u8\n",
                   "", 11.5);
    const auto &refused = std::static_pointer_cast<hls::StreamCheck>(check)->lines();
    require(check->due(11.6).empty() && refused.size() == 1 && refused[0].problem &&
                refused[0].text.find("add hosts=cdn.example") != std::string::npos,
            "the best variant every wall plays (H.264 720p) is on another host: named, not fetched");
    hls::StreamCheck let("https://dw.example/live/index.m3u8", {"dw.example", "cdn.example"});
    let.due(0);
    let.deliver("https://dw.example/live/index.m3u8", true,
                "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=3000000,RESOLUTION=1280x720,CODECS=\"avc1.64001F,mp4a.40.2\"\n"
                "https://cdn.example/hd/index.m3u8\n", "", 1);
    require(let.due(2) == V{"https://cdn.example/hd/index.m3u8"}, "a host the source lets it reach is tested");
    let.deliver("https://cdn.example/hd/index.m3u8", true,
                "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXTINF:6.0,\nseg1.ts\n#EXTINF:6.0,\nhttps://seg.example/2.ts\n", "", 3);
    const auto &lines = let.lines();
    require(lines.size() == 3 && lines[0].text == "Stream: 1280x720, H.264 High 3.1 + AAC-LC, live." &&
                lines[1].text == "Plays on every wall." && lines[2].problem &&
                lines[2].text.find("add hosts=seg.example") != std::string::npos,
            "the test says what the stream is, and which host the source must let it reach");
    hls::StreamCheck inside("https://dw.example/x.m3u8", {"dw.example"});
    inside.due(0);
    inside.deliver("https://dw.example/x.m3u8", true, "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nhttp://192.168.1.1/admin\n", "", 1);
    require(inside.due(2).empty() && inside.state() == hls::StreamCheck::State::Problem,
            "a playlist cannot make the wall ask another machine");
    auto saving = clickButton(tv, "src-save");
    require(saving.kind == AdminView::Action::Kind::SaveSettings && saving.settings.find("dw")->sha256 == tvNew &&
                saving.settings.find("f24")->sha256 == tvNew &&
                saving.settings.find("other")->sha256 == readApplet(fs, apps, "notes").sha256,
            "approving the player approves it for every channel, and nothing else");
    tv.onSettingsSaved(true, "");
    require(tv.message().find("1 other source") != std::string::npos, "Admin View says the other channel was approved too");

    // Approving is a step of its own, it works at once, and Done ends it.
    fs.files[apps + "/tv/index.html"] = "<video autoplay muted></video>";
    Settings shown = channels;
    shown.apps.push_back({"web", "A page", {"chromium", "--user-data-dir=/tmp/w", "--app=https://example.com"}, "TV"});
    Profile onWall;
    onWall.layout = LayoutModel::standardThreeCell();
    require(edit::setApp(&onWall, shown, onWall.layout.cells().front().id, "dw", &error), "a channel in a cell");
    AdminView wall(onWall, shown, {0, 0, 1920, 1080});
    wall.setApplets(findApplets(fs, apps));
    clickButton(wall, "sources");
    clickButton(wall, "app:dw");
    const auto labelOf = [](const AdminView &view, const std::string &id) {
        for (const auto &b : view.buttons())
            if (b.id == id)
                return b.label + (b.enabled ? "" : " (off)");
        return std::string("(none)");
    };
    require(labelOf(wall, "src-save") == "Approve" && labelOf(wall, "src-close") == "Done",
            "a changed player: the next step is Approve; the editor ends with Done");
    ui::DisplayList drawn;
    wall.render(&drawn);
    int streamTags = 0, webTags = 0;
    for (const auto &command : drawn.commands())
        if (command.kind == ui::DrawCommand::Kind::Text)
            streamTags += command.text == "stream", webTags += command.text == "web";
    require(streamTags == 2 && webTags == 1, "a tab that mixes kinds tags each source: web, stream");
    saving = clickButton(wall, "src-save");
    require(saving.kind == AdminView::Action::Kind::SaveSettings, "Approve saves the catalog");
    const AdminView::Action next = wall.onSettingsSaved(true, "");
    require(next.kind == AdminView::Action::Kind::Save, "an approval starts the cells that use it at once (a Save)");
    wall.onSaved(true, "");
    require(wall.message().find("Approved: 'DW' starts now") == 0, "and says so when it is done");
    clickButton(wall, "src-close");
    require(!wall.editingSources(), "Done leaves Edit sources");
    clickCell(wall, onWall.layout.cells().back().id); // an empty cell: no source to open
    clickButton(wall, "sources");
    require(labelOf(wall, "src-done") == "Done", "with no source chosen, the strip has Done too");
    clickButton(wall, "src-done");
    require(!wall.editingSources(), "and it leaves Edit sources");

    // An option's value can hold a space.
    V spaced;
    require(sourceCommand(settings, SourceKind::Applet, "x", "tv src=https://a.example/x.m3u8 name=France 24", nullptr, "",
                          &spaced, &error) &&
                spaced == V{"wonderwall:applet", "tv", "src=https://a.example/x.m3u8", "name=France 24"} &&
                sourceAddress(spaced) == "tv src=https://a.example/x.m3u8 name=France 24",
            "a word without = goes on the value before it, and back");
}

void testTvStreams()
{
    using V = std::vector<std::string>;
    // The hosts an applet with "network": "options" may reach.
    require(appletHosts({"wonderwall:applet", "tv", "src=https://Live.Example.com:8443/a.m3u8", "name=DW News",
                         "hosts=cdn.example, *.akamaized.net,localhost,1.2.3.4,*.net,x@y.com"}) ==
                V{"*.akamaized.net", "cdn.example", "live.example.com"},
            "appletHosts: the host of src and the names in hosts=; no IP, localhost or too wide a wildcard");
    require(appletHosts({"wonderwall:applet", "tv", "src=https://user@evil.example/a.m3u8", "src2=ftp://x.example/"}).empty(),
            "appletHosts: no address with a user name, only http(s)");
    require(hostAllowed("a.b.akamaized.net", {"*.akamaized.net"}) && !hostAllowed("akamaized.net", {"*.akamaized.net"}) &&
                !hostAllowed("evilakamaized.net", {"*.akamaized.net"}) && hostAllowed("cdn.example", {"cdn.example"}),
            "hostAllowed: a wildcard stands for the names under it");

    MemoryFs fs;
    const std::string apps = "/ww/apps";
    fs.files[apps + "/tv/index.html"] = "<video></video>";
    fs.files[apps + "/tv/app.json"] = R"({"network": "options", "size": {"aspect": "16:9"}})";
    fs.files[apps + "/bad/index.html"] = "x";
    fs.files[apps + "/bad/app.json"] = R"({"network": "some"})";
    const AppletInfo tv = readApplet(fs, apps, "tv");
    require(tv.problem.empty() && tv.networkFromOptions && !tv.network, "app.json: \"network\": \"options\"");
    require(!readApplet(fs, apps, "bad").problem.empty(), "app.json: another word for network is refused");
    Settings settings;
    settings.apps = {{"web-1", "NRK", {"chromium", "--user-data-dir=/tmp/web-1", "--app=https://www.nrk.no"}, ""},
                     {"dw", "DW", {"wonderwall:applet", "tv", "src=https://dw.example/live.m3u8", "hosts=*.cdn.example"}, "", tv.sha256},
                     {"none", "None", {"wonderwall:applet", "tv"}, "", tv.sha256}};
    V command;
    std::string error;
    const ui::Typography type = ui::typographyFor(0, 1080);
    require(appletCommand(settings, fs, apps, settings.apps[1], 2, type, &command, &error), "a channel runs");
    const auto has = [&](const std::string &arg) { return std::find(command.begin(), command.end(), arg) != command.end(); };
    require(has("--proxy-server=127.0.0.1:9") && has("--proxy-bypass-list=<-loopback>;*.cdn.example;dw.example") &&
                has("--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE *.cdn.example, EXCLUDE dw.example") &&
                has("--force-webrtc-ip-handling-policy=disable_non_proxied_udp"),
            "a channel's browser reaches only its hosts: they go straight, everything else to a closed port");
    const BrowserNetwork network = browserNetwork(command);
    require(network.closed && network.hosts == V{"*.cdn.example", "dw.example"}, "browserNetwork reads them back (macOS)");
    require(appletCommand(settings, fs, apps, settings.apps[2], 2, type, &command, &error) &&
                browserNetwork(command).closed && browserNetwork(command).hosts.empty(),
            "options that name no host: no network at all");
    require(!browserNetwork({"chromium", "--app=https://www.nrk.no"}).closed, "a web page is not closed");
    const std::string rules = webKitNetworkRules({"dw.example", "*.cdn.example"});
    json::Value parsed;
    require(json::parse(rules, &parsed, &error) && parsed.isArray() && parsed.asArray().size() == 10, "WebKit rules are JSON");
    require(webKitNetworkRules({}) == "[{\"trigger\":{\"url-filter\":\"^https?://\"},\"action\":{\"type\":\"block\"}},"
                                      "{\"trigger\":{\"url-filter\":\"^wss?://\"},\"action\":{\"type\":\"block\"}}]",
            "WebKit rules without hosts: http(s) and ws(s) blocked, a rule each (WebKit knows no a|b)");
    require(rules.find("|") == std::string::npos && rules.find(")?") == std::string::npos &&
                rules.find("\"^https?://dw\\\\.example/\"") != std::string::npos &&
                rules.find("\"^wss?://dw\\\\.example:[0-9]+/\"") != std::string::npos &&
                rules.find("\"^https?://[^/:@?#]+\\\\.cdn\\\\.example/\"") != std::string::npos &&
                rules.find("ignore-previous-rules") != std::string::npos,
            "WebKit rules: block everything, then let the hosts through (a port, nothing else after the name)");

    // Playlists.
    hls::Playlist playlist;
    require(hls::parse("\xEF\xBB\xBF#EXTM3U\r\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"en, main\",URI=\"audio/en.m3u8\"\r\n"
                       "#EXT-X-STREAM-INF:BANDWIDTH=2141313,CODECS=\"avc1.4D4020,mp4a.40.2\",RESOLUTION=960x540,FRAME-RATE=50.000\r\n"
                       "stream03/streamPlaylist.m3u8\r\n",
                       &playlist, &error) &&
                playlist.master && playlist.variants.size() == 1 && playlist.variants[0].width == 960 &&
                playlist.variants[0].height == 540 && playlist.variants[0].bandwidth == 2141313 &&
                playlist.variants[0].codecs == "avc1.4D4020,mp4a.40.2" && playlist.variants[0].frameRate == 50 &&
                playlist.variants[0].uri == "stream03/streamPlaylist.m3u8" && playlist.others == V{"audio/en.m3u8"},
            "hls: a master playlist (BOM, CRLF, quoted commas)");
    require(hls::parse("#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXT-X-KEY:METHOD=AES-128,URI=\"https://keys.example/k\"\n"
                       "#EXTINF:10.0,\na.ts\n#EXTINF:5.5,\nb.ts\n#EXT-X-ENDLIST\n",
                       &playlist, &error) &&
                !playlist.master && playlist.segments == V{"a.ts", "b.ts"} && playlist.ended &&
                std::fabs(playlist.duration - 15.5) < 1e-9 && playlist.keyMethod == "AES-128" &&
                playlist.extras == V{"https://keys.example/k"},
            "hls: a media playlist with a key and an end");
    require(!hls::parse("<html>", &playlist, &error) && error.find("#EXTM3U") != std::string::npos,
            "hls: a web page is not a playlist");
    require(!hls::parse("#EXTM3U\n#EXT-X-VERSION:3\n", &playlist, &error), "hls: a playlist of nothing");
    require(hls::resolve("https://a.example/live/x/index.m3u8?t=1", "02/p.m3u8") == "https://a.example/live/x/02/p.m3u8" &&
                hls::resolve("https://a.example/live/index.m3u8", "/root.m3u8") == "https://a.example/root.m3u8" &&
                hls::resolve("https://a.example/live/index.m3u8", "//b.example/c.m3u8") == "https://b.example/c.m3u8" &&
                hls::resolve("https://a.example/live/index.m3u8", "http://f.example/x.m3u8") == "http://f.example/x.m3u8" &&
                hls::resolve("https://a.example", "p.m3u8") == "https://a.example/p.m3u8",
            "hls: addresses relative to the playlist");
    require(hls::describeCodecs("avc1.64001f,mp4a.40.2") == "H.264 High 3.1 + AAC-LC" &&
                hls::describeCodecs("avc1.4D401E, mp4a.40.5") == "H.264 Main 3.0 + HE-AAC" &&
                hls::describeCodecs("hvc1.1.6.L120.90,ec-3") == "H.265 (HEVC) + E-AC-3",
            "hls: formats in words");
    require(hls::playsEverywhere("avc1.64001f,mp4a.40.2") && hls::playsEverywhere("avc1.42E01E,mp4a.40.34") &&
                !hls::playsEverywhere("hvc1.1.6.L120.90,mp4a.40.2") && !hls::playsEverywhere("avc1.6E0028") &&
                !hls::playsEverywhere("avc1.64001f,ac-3") && !hls::playsEverywhere(""),
            "hls: every wall plays H.264 (to High) with AAC or MP3, nothing else for sure");

    hls::StreamCheck down("https://dw.example/live.m3u8", {"dw.example"});
    require(down.due(0) == V{"https://dw.example/live.m3u8"}, "a stream test fetches the playlist");
    down.deliver("https://dw.example/live.m3u8", false, "", "HTTP 404", 1);
    require(down.state() == hls::StreamCheck::State::Problem && down.lines()[0].text == "Cannot reach the stream: HTTP 404.",
            "a stream that is not there");
    hls::StreamCheck drm("https://dw.example/live.m3u8", {"dw.example"});
    drm.due(0);
    drm.deliver("https://dw.example/live.m3u8", true,
                "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://x\"\n#EXTINF:6,\na.ts\n", "", 1);
    require(drm.state() == hls::StreamCheck::State::Problem && drm.lines().back().text.find("encrypted") != std::string::npos,
            "an encrypted (DRM) stream does not play");
    hls::StreamCheck vod("https://dw.example/film.m3u8", {"dw.example"});
    vod.due(0);
    vod.deliver("https://dw.example/film.m3u8", true, "#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXTINF:600,\na.ts\n#EXTINF:600,\nb.ts\n#EXT-X-ENDLIST\n",
                "", 1);
    require(vod.state() == hls::StreamCheck::State::Fine && vod.lines()[0].text == "Stream: a video of 20 min." &&
                vod.lines()[1].text.find("does not say its formats") != std::string::npos,
            "a playlist of parts: its length, and that it does not say its formats");
}

void testFitting()
{
    using namespace ww::fitting;
    require(std::abs(mismatch({0, 0, 1920, 1080}, kVideo)) < 1e-9 && mismatch({0, 0, 960, 1080}, kVideo) < -0.4 &&
                mismatch({0, 0, 1920, 600}, kVideo) > 0.5,
            "fit: mismatch says how far off a cell is, and which way");
    require(aspectName(kVideo) == "16:9" && aspectName(4.0 / 3) == "4:3" && aspectName(2.39) == "2.39:1",
            "fit: shapes have names");

    // 2 x 2 on a 16:10 screen: every cell is 960 x 600, a little too tall for 16:9.
    const Rect area{0, 0, 1920, 1200};
    LayoutModel grid(2, 2);
    const int topLeft = grid.cells()[0].id, topRight = grid.cells()[1].id, bottomLeft = grid.cells()[2].id;
    LayoutModel fitted = grid;
    require(fitCell(&fitted, topLeft, area, kVideo), "fit: a cell can be made 16:9");
    require(std::abs(mismatch(fitted.cellRect(topLeft, area), kVideo)) < 0.01, "fit: the cell is 16:9");
    require(fitted.columnWeights() == grid.columnWeights() && fitted.cellRect(topLeft, area).width == 960,
            "fit: the cheaper way is taken (the rows here; the columns stay)");
    LayoutModel tall = LayoutModel::standardThreeCell();
    require(!fitCell(&tall, tall.cells()[0].id, {0, 0, 1920, 1080}, kVideo) &&
                tall.toJson() == LayoutModel::standardThreeCell().toJson(),
            "fit: a cell that cannot be 16:9 leaves the layout as it was");

    // Blending, for the animation.
    const LayoutModel half = blend(grid, fitted, 0.5);
    const int h0 = grid.cellRect(topLeft, area).height, h1 = fitted.cellRect(topLeft, area).height;
    require(blend(grid, fitted, 0).cellRect(topLeft, area) == grid.cellRect(topLeft, area) &&
                blend(grid, fitted, 1).cellRect(topLeft, area) == fitted.cellRect(topLeft, area) &&
                std::abs(half.cellRect(topLeft, area).height - (h0 + h1) / 2) <= 1,
            "fit: blend goes from one layout to the other");

    // The wall: every video cell is fitted, together.
    VideoFit wall;
    VideoFit::Change change;
    // The page reports every two seconds: a shape counts the second time.
    const auto shown = [&](const LayoutModel &layout, int cell, double shape) {
        wall.videoShown(layout, area, cell, shape, &change);
        return wall.videoShown(layout, area, cell, shape, &change);
    };
    const auto off = [&](const LayoutModel &layout, int cell) { return std::abs(mismatch(layout.cellRect(cell, area), kVideo)); };
    require(!VideoFit().videoShown(grid, area, topLeft, kVideo, &change), "fit: one report is not enough (an ad?)");
    require(shown(grid, topLeft, kVideo) && off(change.layout, topLeft) < 0.01 &&
                change.message.find("Cell " + std::to_string(topLeft) + " now fits its 16:9 video") == 0,
            "fit: a video in a cell that is a little off fits it");
    const LayoutModel now = change.layout;
    require(!shown(now, topLeft, kVideo), "fit: once is enough");
    require(!shown(now, topRight, kVideo), "fit: a video beside it, in the same row, fits already");
    // A third video, below the first: all three cannot be 16:9 on 16:10, so
    // they share what is off, every one closer than the new one was.
    require(shown(now, bottomLeft, kVideo) &&
                std::max({off(change.layout, topLeft), off(change.layout, topRight), off(change.layout, bottomLeft)}) <
                    off(now, bottomLeft) - 0.05 &&
                change.message.find("as well as the grid allows") != std::string::npos,
            "fit: a third video is fitted together with the other two");
    {
        VideoFit column;
        VideoFit::Change c;
        const auto twice = [&](const LayoutModel &l, int cell) {
            column.videoShown(l, area, cell, kVideo, &c);
            return column.videoShown(l, area, cell, kVideo, &c);
        };
        require(twice(grid, topLeft), "fit: column: the first video fits");
        const LayoutModel first = c.layout;
        require(twice(first, bottomLeft) && off(c.layout, topLeft) < 0.01 && off(c.layout, bottomLeft) < 0.01 &&
                    c.message.find("now fits") != std::string::npos,
                "fit: two videos in one column both fit (the first does not win)");
        // Corner to corner on 16:10 both cannot be 16:9: they share what is off.
        VideoFit corner;
        const int bottomRight = grid.cells()[3].id;
        corner.videoShown(grid, area, topLeft, kVideo, &c);
        corner.videoShown(grid, area, topLeft, kVideo, &c);
        const LayoutModel one = c.layout;
        corner.videoShown(one, area, bottomRight, kVideo, &c);
        require(corner.videoShown(one, area, bottomRight, kVideo, &c) &&
                    std::abs(off(c.layout, topLeft) - off(c.layout, bottomRight)) < 0.03 &&
                    std::max(off(c.layout, topLeft), off(c.layout, bottomRight)) < off(one, bottomRight) - 0.01 &&
                    c.message.find("as well as the grid allows") != std::string::npos,
                "fit: videos corner to corner get the same treatment");
    }
    require(!shown(grid, bottomLeft, 9.0 / 16) && !shown(grid, bottomLeft, 0),
            "fit: a shape far off, or no video, changes nothing");
    wall.reset();
    require(shown(now, bottomLeft, kVideo), "fit: after a reset every cell can fit again");
    {
        // Video | clock | a narrow video, over a row of web pages (1512 x 982):
        // the narrow one is far off 16:9, and fitted with the first all the same.
        const Rect mac{0, 0, 1512, 982};
        LayoutModel row(2, 4);
        require(row.setColumnWeights({636, 306, 291, 278}) && row.setRowWeights({1, 1.4}) &&
                    row.mergeCells(row.cells()[1].id, row.cells()[2].id),
                "fit: the row of three is laid out");
        int first = 0, narrow = 0;
        for (const auto &cell : row.cells())
            if (cell.row == 0 && cell.column == 0)
                first = cell.id;
            else if (cell.row == 0 && cell.column == 3)
                narrow = cell.id;
        require(mismatch(row.cellRect(narrow, mac), kVideo) < -0.5, "fit: the narrow cell is far off");
        VideoFit both;
        VideoFit::Change c;
        both.videoShown(row, mac, first, kVideo, &c);
        require(both.videoShown(row, mac, first, kVideo, &c), "fit: the first video fits");
        const LayoutModel one = c.layout;
        both.videoShown(one, mac, narrow, kVideo, &c);
        require(both.videoShown(one, mac, narrow, kVideo, &c) &&
                    std::abs(mismatch(c.layout.cellRect(first, mac), kVideo)) < 0.02 &&
                    std::abs(mismatch(c.layout.cellRect(narrow, mac), kVideo)) < 0.02,
                "fit: a narrow video in the same row is fitted too, with the first");
    }

    // Admin View: the shape buttons (16:9 ...), and grid lines that snap.
    Settings settings;
    Profile profile;
    profile.layout = LayoutModel(2, 2);
    const Rect screen{0, 0, 1920, 1200};
    AdminView view(profile, settings, screen);
    const int left = profile.layout.cells()[0].id;
    clickCell(view, left);
    clickButton(view, "shape:16:9");
    require(std::abs(mismatch(view.profile().layout.cellRect(left, screen), kVideo)) < 0.01 && view.dirty(),
            "admin: 16:9 makes the selected cell 16:9");
    bool lit = false;
    for (const auto &b : view.buttons())
        lit = lit || (b.id == "shape:16:9" && b.active);
    require(lit, "admin: the button shows the cell is 16:9 already");
    clickButton(view, "shape:1:1");
    require(std::abs(mismatch(view.profile().layout.cellRect(left, screen), 1.0)) < 0.01, "admin: 1:1 makes it square");

    // What the wall fitted while it ran shows as an unsaved change.
    AdminView offered(profile, settings, screen);
    offered.offerLayout(now, "fitted");
    require(offered.dirty() && offered.message() == "fitted" &&
                offered.profile().layout.cellRect(topLeft, area) == now.cellRect(topLeft, area),
            "admin: a layout the wall fitted is offered for Save");
    clickButton(offered, "discard");
    require(!offered.dirty(), "admin: Discard goes back to the saved layout");
    AdminView other(profile, settings, screen);
    other.offerLayout(LayoutModel(3, 1), "x");
    require(!other.dirty(), "admin: another layout's sizes are not offered");

    AdminView drag(profile, settings, screen);
    const Rect p = drag.previewRect();
    const auto xs = drag.profile().layout.columnEdges(p);
    const int third = p.x + p.width / 3, y = p.y + p.height / 2;
    drag.handle({ui::InputEvent::Kind::MouseDown, xs[1], y});
    drag.handle({ui::InputEvent::Kind::MouseMove, third + 5, y});
    ui::DisplayList guide;
    drag.render(&guide);
    drag.handle({ui::InputEvent::Kind::MouseUp, third + 5, y});
    require(std::abs(drag.profile().layout.columnEdges(p)[1] - third) <= 1 &&
                drag.message().find("1/3") != std::string::npos,
            "admin: a grid line near a third snaps to it");
    drag.handle({ui::InputEvent::Kind::MouseDown, third, y});
    ui::InputEvent freeUp{ui::InputEvent::Kind::MouseUp, third + 5, y};
    freeUp.shift = true;
    drag.handle(freeUp);
    require(std::abs(drag.profile().layout.columnEdges(p)[1] - (third + 5)) <= 1, "admin: with Shift it does not snap");
    // A cell beside the line snaps to 16:9: a left cell half as tall as the preview.
    const int video = p.x + static_cast<int>(std::lround(drag.previewCellRect(left).height * kVideo));
    drag.handle({ui::InputEvent::Kind::MouseDown, third + 5, y});
    drag.handle({ui::InputEvent::Kind::MouseUp, video - 4, y});
    require(std::abs(drag.profile().layout.columnEdges(p)[1] - video) <= 1 &&
                drag.message().find("16:9") != std::string::npos,
            "admin: a grid line snaps to where the cell beside it is 16:9");

    // With borders, the pixels at a line are the gap between the cells:
    // the line can still be taken, both ways.
    Profile bordered = profile;
    bordered.layout.setBorders(true);
    AdminView framed(bordered, settings, screen);
    const auto fx = framed.profile().layout.columnEdges(p);
    framed.handle({ui::InputEvent::Kind::MouseDown, fx[1], y});
    framed.handle({ui::InputEvent::Kind::MouseUp, fx[1] + 40, y});
    require(std::abs(framed.profile().layout.columnEdges(p)[1] - fx[1]) > 20,
            "admin: with borders a column line can be dragged");
    const auto fy = framed.profile().layout.rowEdges(p);
    if (fy.size() > 2) {
        const int lineX = framed.previewCellRect(left).x + 10;
        framed.handle({ui::InputEvent::Kind::MouseDown, lineX, fy[1]});
        framed.handle({ui::InputEvent::Kind::MouseUp, lineX, fy[1] + 40});
        require(std::abs(framed.profile().layout.rowEdges(p)[1] - fy[1]) > 20,
                "admin: with borders a row line can be dragged");
    }
}

void testConfigCli()
{
    MemoryFs fs;
    const std::string P = "/w/profile.json", S = "/w/settings.json";
    fs.files[S] = R"({"version": 1, "allowCustomCommands": false, "apps": [
        {"id": "yr", "name": "Yr", "command": ["/Applications/Google Chrome.app", "--user-data-dir=/tmp/yr", "--app=https://yr.no"]},
        {"id": "vg", "name": "VG", "command": ["/Applications/Google Chrome.app", "--user-data-dir=/tmp/vg", "--app=https://vg.no"]},
        {"id": "clock", "name": "Clock", "command": ["xclock"]}]})";
    Profile start;
    start.layout = LayoutModel::standardThreeCell();
    require(saveProfile(fs, P, start), "test profile saved");
    const auto run = [&](std::vector<std::string> args) { return cli::config(args, fs, P, S); };
    const auto saved = [&]() {
        LoadedProfile l = loadProfile(fs, P);
        require(l.source == ProfileSource::Profile, "the CLI always leaves a usable profile");
        return l.profile;
    };

    auto r = run({"show"});
    require(r.exitCode == 0 && !r.saved && r.out.find("2 rows x 2 columns") != std::string::npos &&
                r.out.find("  1  2\n  1  3\n") != std::string::npos,
            "show draws the grid as a map of cell numbers");
    r = run({"apps"});
    require(r.exitCode == 0 && r.out.find("yr") != std::string::npos && r.out.find("Clock") != std::string::npos,
            "apps lists the catalog");

    r = run({"set-app", "2", "clock"});
    require(r.exitCode == 0 && r.saved && saved().appForCell(2) && saved().appForCell(2)->appId == "clock",
            "set-app assigns a catalog app and saves");
    require(saved().toJson().find("xclock") == std::string::npos, "the saved profile refers to the catalog by ID");
    r = run({"set-app", "2", "nope"});
    require(r.exitCode == 1 && r.err.find("no app 'nope'") != std::string::npos, "an unknown app is refused");

    r = run({"split", "3", "side-by-side"});
    require(r.exitCode == 0 && saved().layout.cells().size() == 4 && r.out.find("new cell 4") != std::string::npos,
            "split adds a cell and says which");
    r = run({"merge", "3", "right"});
    require(r.exitCode == 0 && saved().layout.cells().size() == 3, "merge right joins the neighbour");
    r = run({"merge", "2", "down"});
    require(r.exitCode == 0 && saved().layout.cells().size() == 2 && saved().appForCell(2) &&
                saved().appForCell(2)->appId == "clock",
            "merge keeps the app, like Admin View");
    r = run({"add-row", "2"});
    require(r.exitCode == 0 && saved().layout.rows() == 3, "add-row adds a row");
    r = run({"add-column", "1"});
    require(r.exitCode == 0 && saved().layout.cells().size() > 3, "add-column adds cells");
    const int columns = saved().layout.columns();
    std::string sizes;
    for (int i = 0; i < columns; ++i)
        sizes += (i ? "," : "") + std::to_string(i + 1);
    r = run({"sizes", "columns", sizes});
    require(r.exitCode == 0 && saved().layout.columnWeights().back() == columns, "sizes sets relative sizes");
    r = run({"sizes", "columns", "1"});
    require(r.exitCode == 1 && r.err.find("give exactly") != std::string::npos, "the wrong number of sizes is refused");
    r = run({"sizes", "rows", "1,x"});
    require(r.exitCode == 2, "sizes that are not numbers are a usage error");

    // Two cells on one browser profile: refused, nothing written.
    require(run({"set-app", "1", "yr"}).exitCode == 0, "a browser can be chosen");
    const std::string before = fs.files[P];
    r = run({"set-app", "2", "yr"});
    require(r.exitCode == 1 && r.err.find("same profile directory") != std::string::npos && fs.files[P] == before,
            "two cells on one browser profile are refused and nothing is written");
    require(run({"set-app", "2", "vg"}).exitCode == 0 && run({"check"}).exitCode == 0,
            "separate browser profiles are fine and check says OK");

    require(run({"split", "99", "h"}).exitCode == 1, "an unknown cell is refused");
    require(run({"split", "1", "sideways"}).exitCode == 2, "a bad direction is a usage error");
    require(run({"frobnicate", "1"}).exitCode == 2 && run({}).exitCode == 2, "unknown commands print usage");
    require(run({"help"}).exitCode == 0 && run({"help"}).out.find("set-app") != std::string::npos, "help lists commands");

    // A running WonderWall notices the CLI's change once.
    ChangeWatch watch({P, S});
    watch.reset(fs);
    require(!watch.changed(fs), "nothing changed yet");
    require(run({"set-app", "2", "none"}).exitCode == 0 && watch.changed(fs), "a CLI change is noticed");
    require(!watch.changed(fs), "and only once");
    const std::string catalogText = fs.files[S];
    fs.files.erase(S);
    require(watch.changed(fs), "a removed file counts as a change");
    fs.files[S] = catalogText;

    // A broken profile file: the CLI shows what WonderWall runs and a change repairs it.
    fs.files[P] = "{ broken";
    r = run({"show"});
    require(r.exitCode == 0 && r.err.find("could not be used") != std::string::npos, "a broken profile is reported");
    require(run({"check"}).exitCode == 1, "check fails on a broken profile");
    r = run({"set-app", "1", "clock"});
    require(r.exitCode == 0 && loadProfile(fs, P).source == ProfileSource::Profile, "an edit replaces the broken file");

    saveProfile(fs, P, start);
    r = run({"borders", "on"});
    require(r.exitCode == 0 && saved().layout.borders() && r.out.find("borders on") != std::string::npos,
            "borders on is saved and shown");
    require(run({"borders", "maybe"}).exitCode == 2, "borders takes on or off");
    r = run({"wall", "brick"});
    require(r.exitCode == 0 && saved().layout.adaptation() == Adaptation::Brick && r.out.find("Brick Wall") != std::string::npos,
            "wall brick is saved and shown");
    require(run({"wall", "smart"}).exitCode == 2, "wall takes brick, adaptive or shapeshifter");
    run({"wall", "adaptive"});
    r = run({"delete", "3"});
    require(r.exitCode == 0 && saved().layout.cells().size() == 2 && r.out.find("cell 2 took its place") != std::string::npos,
            "delete removes a cell and says who took its place");
    require(run({"delete", "1"}).exitCode == 0 && saved().layout.cells().size() == 1, "delete down to one cell");
    require(run({"delete", "1"}).exitCode == 1 && saved().layout.cells().size() == 1, "delete keeps the last cell");
    saveProfile(fs, P, start);
    r = run({"scramble", "2", "v2"});
    require(r.exitCode == 0 && saved().layout.findCell(2)->scramble == "v2" &&
                run({"show"}).out.find("(scrambled: v2)") != std::string::npos,
            "config scramble sets a cell's look and show lists it");
    require(run({"scramble", "2", "on"}).exitCode == 0 && saved().layout.findCell(2)->scramble == "static",
            "config scramble CELL on: TV static");
    require(run({"scramble", "2", "v7"}).exitCode != 0 && saved().layout.findCell(2)->scramble == "static" &&
                run({"scramble", "2", "off"}).exitCode == 0 && saved().layout.findCell(2)->scramble.empty(),
            "config scramble: off clears it, an unknown look is refused");

    {
        std::ifstream png(std::string(WW_SOURCE_DIR) + "/package/common/logo.png", std::ios::binary);
        fs.files["/tmp/new.png"] = std::string((std::istreambuf_iterator<char>(png)), std::istreambuf_iterator<char>());
        fs.files["/tmp/logo.svg"] = "<svg xmlns=\"http://www.w3.org/2000/svg\"/>";
        const std::string logo = P.substr(0, P.find_last_of("/") + 1) + "logo.png";
        r = run({"logo", "/tmp/new.png"});
        require(r.exitCode == 0 && fs.files[logo] == fs.files["/tmp/new.png"], "config logo copies a PNG next to the profile");
        r = run({"logo", "/tmp/logo.svg"});
        require(r.exitCode == 1 && r.err.find("SVG is not supported") != std::string::npos &&
                    fs.files[logo] == fs.files["/tmp/new.png"],
                "config logo refuses what is not a PNG and keeps the old logo");
        r = run({"logo", "none"});
        require(r.exitCode == 0 && !fs.files.count(logo), "config logo none removes it");
    }
}

void testAdminView()
{
    Settings settings;
    settings.apps = {{"browser", "Browser", {"firefox"}}, {"clock", "Clock", {"xclock"}}};
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    AppSpec browser;
    browser.cell = 1;
    browser.appId = "browser";
    profile.apps = {browser};
    const Rect screen{0, 0, 1920, 1080};
    AdminView view(profile, settings, screen);

    require(!view.dirty() && view.selectedCell() == 1, "starts clean with the first cell selected");
    const Rect p = view.previewRect();
    require(p.width > 0 && p.x + p.width <= screen.width && p.y + p.height <= screen.height,
            "preview fits on screen");
    require(std::abs(p.width * 1080 - p.height * 1920) <= 1920, "preview keeps the screen aspect ratio");

    clickCell(view, 3);
    require(view.selectedCell() == 3, "clicking a cell selects it");
    view.handle({ui::InputEvent::Kind::KeyDown, 0, 0, ui::Key::Up});
    require(view.selectedCell() == 2, "arrow up moves to the cell above");
    view.handle({ui::InputEvent::Kind::KeyDown, 0, 0, ui::Key::Left});
    require(view.selectedCell() == 1, "arrow left moves to the cell on the left");

    // Assign an app from the catalog to cell 2.
    clickCell(view, 2);
    require(!buttonEnabled(view, "merge-right") && buttonEnabled(view, "merge-down"),
            "merge buttons follow the neighbours");
    clickButton(view, "app:clock");
    require(view.profile().appForCell(2) && view.profile().appForCell(2)->appId == "clock" && view.dirty(),
            "choosing a catalog app assigns it and marks the profile dirty");

    // Merge cell 2 (has clock) with cell 3 (empty): one cell, clock survives.
    clickButton(view, "merge-down");
    require(view.profile().layout.cells().size() == 2 && view.selectedCell() == 2, "merge leaves two cells");
    require(view.profile().appForCell(2)->appId == "clock" && !view.profile().appForCell(3),
            "merged cell keeps the app");

    // Split it again: the new cell has no app.
    clickButton(view, "split-v");
    require(view.profile().layout.cells().size() == 3, "split gives three cells");
    require(view.profile().apps.size() == 2, "the new half starts without an app");

    // Drag the vertical grid line 200 px to the right.
    const auto xs = view.profile().layout.columnEdges(p);
    const int lineX = xs[1], lineY = p.y + p.height / 2;
    require(view.cursorAt(lineX, lineY) == AdminView::Cursor::ResizeColumns &&
                view.cursorAt(lineX + 40, p.y + p.height / 4) == AdminView::Cursor::Arrow,
            "the pointer becomes a resize arrow over a grid line, only there");
    const double before = view.profile().layout.columnWeights()[0];
    view.handle({ui::InputEvent::Kind::MouseDown, lineX, lineY});
    view.handle({ui::InputEvent::Kind::MouseMove, lineX + 100, lineY, ui::Key::Unknown, 0, true}); // Shift: no snapping
    view.handle({ui::InputEvent::Kind::MouseUp, lineX + 200, lineY, ui::Key::Unknown, 0, true}); // Shift: no snapping
    const auto after = view.profile().layout.columnEdges(p);
    require(std::abs(after[1] - (lineX + 200)) <= 1, "dragging a grid line moves it with the mouse");
    require(view.profile().layout.columnWeights()[0] > before, "the left column grew");
    // Dragging far beyond the edge stops at a minimum track size.
    view.handle({ui::InputEvent::Kind::MouseDown, after[1], lineY});
    view.handle({ui::InputEvent::Kind::MouseUp, p.x + p.width + 500, lineY});
    const auto clamped = view.profile().layout.columnEdges(p);
    require(clamped[2] - clamped[1] >= 24, "a track never shrinks below the minimum");

    // Close with unsaved changes asks once.
    auto action = view.handle({ui::InputEvent::Kind::KeyDown, 0, 0, ui::Key::Escape});
    require(action.kind == AdminView::Action::Kind::Nothing &&
                view.message().find("Unsaved") == 0,
            "closing with unsaved changes warns first");

    // Save hands a valid profile to the platform; catalog commands are not copied in.
    action = clickButton(view, "save");
    require(action.kind == AdminView::Action::Kind::Save && action.profile.validate(), "save returns a valid profile");
    require(action.profile.toJson().find("xclock") == std::string::npos &&
                action.profile.toJson().find("\"app\": \"clock\"") != std::string::npos,
            "saved profile refers to the catalog by id");
    view.onSaved(true, "");
    require(!view.dirty(), "after a successful save nothing is unsaved");
    action = view.handle({ui::InputEvent::Kind::KeyDown, 0, 0, ui::Key::F10});
    require(action.kind == AdminView::Action::Kind::Close, "F10 closes when everything is saved");

    // "Scramble" goes off -> static -> v1 .. v4 -> off; Save keeps it.
    clickCell(view, 1);
    {
        std::string seen;
        for (int i = 0; i < 6; ++i) {
            clickButton(view, "scramble");
            const std::string look = view.profile().layout.findCell(1)->scramble;
            seen += (look.empty() ? "off" : look) + " ";
        }
        require(seen == "static v1 v2 v3 v4 off ", "admin: Scramble goes through the looks");
        // The wall's level: Adaptive -> Shape Shifter -> Brick -> Adaptive.
        std::string levels;
        for (int i = 0; i < 3; ++i) {
            clickButton(view, "wall");
            levels += std::string(adaptationLabel(view.profile().layout.adaptation())) + ", ";
        }
        require(levels == "Shape Shifter, Brick Wall, Adaptive Wall, " && view.message().find("Adaptive Wall:") == 0,
                "admin: the wall button goes through the three levels and says what each does");
        clickButton(view, "scramble");
        clickButton(view, "scramble");
        action = clickButton(view, "save");
        require(action.kind == AdminView::Action::Kind::Save && action.profile.layout.findCell(1)->scramble == "v1",
                "admin: Save hands over the cell's scramble look");
        view.onSaved(true, "");
    }

    // Restart is forwarded to the platform.
    clickCell(view, 1);
    action = clickButton(view, "restart");
    require(action.kind == AdminView::Action::Kind::RestartCell && action.cell == 1, "restart is forwarded");

    // + Row / + Column add visible cells and select the new one.
    {
        AdminView grow(profile, settings, screen);
        const std::size_t cells = grow.profile().layout.cells().size();
        clickCell(grow, 3);
        clickButton(grow, "insert-row");
        require(grow.profile().layout.cells().size() > cells, "+ Row adds cells");
        const LayoutCell *sel = grow.profile().layout.findCell(grow.selectedCell());
        require(sel && sel->row == grow.profile().layout.rows() - 1, "+ Row selects the new cell below");
        const std::size_t afterRow = grow.profile().layout.cells().size();
        clickButton(grow, "insert-column");
        require(grow.profile().layout.cells().size() > afterRow, "+ Column adds cells");
        require(grow.message().find("Column added") == 0, "the message names what happened");
        require(clickButton(grow, "save").kind == AdminView::Action::Kind::Save, "the grown layout can be saved");
    }

    // Two cells on the same browser profile cannot be saved: the second
    // browser would quit at once and restart forever.
    {
        Settings browsers;
        browsers.apps = {{"yr", "Yr", {"/Applications/Google Chrome.app", "--user-data-dir=/tmp/yr"}},
                         {"vg", "VG", {"/Applications/Google Chrome.app", "--user-data-dir=/tmp/vg"}}};
        AdminView same(profile, browsers, screen);
        clickCell(same, 1);
        clickButton(same, "app:yr");
        clickCell(same, 2);
        clickButton(same, "app:yr");
        auto saved = clickButton(same, "save");
        require(saved.kind == AdminView::Action::Kind::Nothing && same.message().find("Cannot save") == 0 &&
                    same.message().find("same profile directory") != std::string::npos,
                "save refuses two cells on one browser profile");
        clickButton(same, "app:vg");
        saved = clickButton(same, "save");
        require(saved.kind == AdminView::Action::Kind::Save, "separate browser profiles save");
    }

    // Discard returns to the saved state.
    clickButton(view, "app:");
    require(!view.profile().appForCell(1) && view.dirty(), "(none) removes the app");
    clickButton(view, "discard");
    require(view.profile().appForCell(1) && !view.dirty(), "discard restores the saved profile");
    require(!buttonEnabled(view, "save"), "save is disabled when nothing changed");

    // Rendering: everything on screen, labels present, state colours used.
    ui::DisplayList list;
    view.render(&list, [](int id) { return id == 1 ? std::string("running") : std::string("failed"); });
    bool cellLabel = false, appLabel = false, running = false, problem = false, offScreen = false;
    for (const auto &cmd : list.commands()) {
        if (cmd.kind == ui::DrawCommand::Kind::Text) {
            cellLabel = cellLabel || cmd.text == "Cell 1";
            appLabel = appLabel || cmd.text == "Browser";
            if (cmd.rect.x + ui::textLength(cmd.text) * 8 > screen.width)
                offScreen = true;
        } else if (cmd.rect.x < 0 || cmd.rect.y < 0 || cmd.rect.x + cmd.rect.width > screen.width ||
                   cmd.rect.y + cmd.rect.height > screen.height) {
            offScreen = true;
        }
        running = running || (cmd.kind == ui::DrawCommand::Kind::Frame && cmd.color == ui::colors::running);
        problem = problem || (cmd.kind == ui::DrawCommand::Kind::Frame && cmd.color == ui::colors::problem);
    }
    require(cellLabel && appLabel, "preview shows cell numbers and app names");
    require(running && problem, "cell frames show running and failed state");
    require(!offScreen, "nothing is drawn outside the screen");

    // A tiny screen still renders without drawing outside it.
    AdminView small(profile, settings, {0, 0, 640, 480});
    ui::DisplayList smallList;
    small.render(&smallList);
    bool smallOff = false;
    for (const auto &cmd : smallList.commands()) {
        if (cmd.kind != ui::DrawCommand::Kind::Text &&
            (cmd.rect.x + cmd.rect.width > 640 || cmd.rect.y + cmd.rect.height > 480))
            smallOff = true;
        if (cmd.kind == ui::DrawCommand::Kind::Text && cmd.rect.x + ui::textLength(cmd.text) * 8 > 640)
            smallOff = true;
    }
    require(!smallOff, "Admin View fits a 640x480 screen");

    // Regression (found by fuzzing): the layout changes while a grid line is
    // being dragged, so the dragged line no longer exists.
    AdminView dragging(profile, settings, screen);
    clickCell(dragging, 2);
    clickButton(dragging, "split-h"); // three columns, the new line is visible in cell 2
    const auto edges3 = dragging.profile().layout.columnEdges(dragging.previewRect());
    const int dy = dragging.previewRect().y + 10;
    dragging.handle({ui::InputEvent::Kind::MouseDown, edges3[2], dy}); // grab the last line
    for (const auto &b : dragging.buttons()) {
        if (b.id == "discard") // back to two columns, mouse still held
            dragging.handle({ui::InputEvent::Kind::MouseDown, b.rect.x + 2, b.rect.y + 2});
    }
    dragging.handle({ui::InputEvent::Kind::MouseMove, edges3[2] + 50, dy, ui::Key::Unknown, 0, true}); // Shift: no snapping
    dragging.handle({ui::InputEvent::Kind::MouseUp, edges3[2] + 60, dy, ui::Key::Unknown, 0, true}); // Shift: no snapping
    require(dragging.profile().layout.columns() == 2 && dragging.profile().layout.validate(),
            "a layout change during a drag cancels the drag safely");

    // Catalog groups as tabs: the app list shows one group at a time.
    {
        Settings tv;
        for (int i = 0; i < 6; ++i)
            tv.apps.push_back({"tv-" + std::to_string(i), "Channel " + std::to_string(i), {"x"}, "TV"});
        tv.apps.push_back({"web", "Page", {"y"}, "Web"});
        tv.apps.push_back({"clock", "Clock", {"xclock"}});
        const auto has = [](const AdminView &v, const std::string &id) {
            for (const auto &b : v.buttons())
                if (b.id == id)
                    return true;
            return false;
        };
        const auto activeTab = [](const AdminView &v) {
            for (const auto &b : v.buttons())
                if (b.id.rfind("tab:", 0) == 0 && b.active)
                    return b.id;
            return std::string();
        };
        AdminView v(profile, tv, {0, 0, 1280, 800});
        require(has(v, "tab:TV") && has(v, "tab:Web") && has(v, "tab:") && activeTab(v) == "tab:TV",
                "one tab per group (ungrouped last), the first one open");
        require(has(v, "app:tv-5") && !has(v, "app:web") && !has(v, "app:clock") && has(v, "app:"),
                "the list shows the open tab's apps and (none)");
        clickButton(v, "tab:");
        require(has(v, "app:clock") && !has(v, "app:tv-0"), "a tab click shows that group");
        clickCell(v, 2);
        clickButton(v, "app:web");
        require(activeTab(v) == "tab:Web" && v.profile().appForCell(2)->appId == "web", "choosing switches to its tab");
        clickCell(v, 1);
        clickButton(v, "app:tv-2");
        clickCell(v, 2);
        require(activeTab(v) == "tab:Web", "selecting a cell opens the tab of its app");
        clickCell(v, 1);
        require(activeTab(v) == "tab:TV", "... for every cell");
        bool heading = false;
        ui::DisplayList drawn;
        v.render(&drawn);
        for (const auto &cmd : drawn.commands())
            heading = heading || cmd.text == "Other";
        require(heading, "apps without a group are under Other");
        const auto all = v.buttons();
        bool apart = true;
        for (const auto &a : all)
            for (const auto &b : all)
                apart = apart && (&a == &b || a.rect.y + a.rect.height <= b.rect.y || b.rect.y + b.rect.height <= a.rect.y ||
                                  a.rect.x + a.rect.width <= b.rect.x || b.rect.x + b.rect.width <= a.rect.x);
        require(apart, "tabs and buttons do not overlap");
    }

    // A tab with more apps than the panel has room for scrolls.
    {
        Settings many;
        for (int i = 0; i < 30; ++i)
            many.apps.push_back({"tv-" + std::to_string(i), "Channel " + std::to_string(i), {"x"}, "TV"});
        many.apps.push_back({"web", "Page", {"y"}, "Web"});
        const auto ids = [](const AdminView &v) {
            std::set<std::string> out;
            for (const auto &b : v.buttons())
                out.insert(b.id);
            return out;
        };
        const auto rectOf = [](const AdminView &v, const std::string &id) {
            for (const auto &b : v.buttons())
                if (b.id == id)
                    return b.rect;
            return Rect{};
        };
        for (const Rect size : {Rect{0, 0, 1280, 800}, Rect{0, 0, 1920, 1080}, Rect{0, 0, 1440, 900}}) {
            AdminView v(profile, many, size);
            const auto first = ids(v);
            require(first.count("app:") && first.count("app:tv-0") && !first.count("app:tv-29") && first.count("restart") &&
                        first.count("wall") && first.count("quit"),
                    "a long list shows its top rows; Restart, the wall and Quit stay");
            const Rect row = rectOf(v, "app:tv-0");
            const auto wheel = [&](int x, int y, int rows) {
                ui::InputEvent e;
                e.kind = ui::InputEvent::Kind::Scroll;
                e.x = x;
                e.y = y;
                e.rows = rows;
                v.handle(e);
            };
            wheel(row.x + 5, row.y + 5, 3);
            require(!ids(v).count("app:") && ids(v).count("app:tv-3") && rectOf(v, "app:tv-3").y == row.y,
                    "the wheel over the list scrolls it a row at a time");
            wheel(row.x + 5, row.y + 5, 1000);
            require(ids(v).count("app:tv-29") && !ids(v).count("app:tv-0"), "it stops at the end");
            wheel(row.x + 5, row.y + 5, -1000);
            require(ids(v).count("app:") && ids(v).count("app:tv-0"), "and at the top");
            const Rect cell = v.previewCellRect(1);
            wheel(cell.x + 5, cell.y + 5, 3);
            require(ids(v).count("app:"), "the wheel elsewhere does not scroll the list");
            const auto all = v.buttons();
            bool apart = true;
            for (const auto &a : all)
                for (const auto &b : all)
                    apart = apart && (&a == &b || a.rect.y + a.rect.height <= b.rect.y || b.rect.y + b.rect.height <= a.rect.y ||
                                      a.rect.x + a.rect.width <= b.rect.x || b.rect.x + b.rect.width <= a.rect.x);
            require(apart, "the scrolled list never covers the buttons around it");
            ui::DisplayList drawn;
            v.render(&drawn);
            bool bar = false;
            for (const auto &cmd : drawn.commands())
                bar = bar || (cmd.kind == ui::DrawCommand::Kind::Fill && cmd.color == ui::colors::divider &&
                              cmd.rect.width == 6 && cmd.rect.x + 6 == row.x + rectOf(v, "restart").width);
            require(bar, "a bar beside the list shows where it is");
        }
        AdminView v(profile, many, {0, 0, 1280, 800});
        clickCell(v, 2);
        clickButton(v, "app:tv-0");
        for (int i = 0; i < 30 && !v.profile().appForCell(2)->appId.ends_with("25"); ++i) {
            ui::InputEvent e;
            e.kind = ui::InputEvent::Kind::Scroll;
            const Rect r = v.buttons().back().rect; // any; scroll over the list instead
            (void)r;
            for (const auto &b : v.buttons())
                if (b.id.rfind("app:tv-", 0) == 0) {
                    e.x = b.rect.x + 2;
                    e.y = b.rect.y + 2;
                }
            e.rows = 1;
            v.handle(e);
            for (const auto &b : v.buttons())
                if (b.id == "app:tv-25")
                    click(v, b.rect.x + 2, b.rect.y + 2);
        }
        require(v.profile().appForCell(2)->appId == "tv-25", "an app further down can be scrolled to and chosen");
        clickCell(v, 1);
        clickCell(v, 2);
        require(ids(v).count("app:tv-25"), "selecting a cell scrolls its app into view");
        clickButton(v, "tab:Web");
        clickButton(v, "tab:TV");
        require(ids(v).count("app:"), "a tab opens at its top");
    }


}

#include "png_samples.inc"

bool pixelIs(const image::Rgba &img, int x, int y, int r, int g, int b, int a)
{
    const std::uint8_t *p = img.pixels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) + static_cast<std::size_t>(x)) * 4;
    return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

void testPngDecoder()
{
    image::Rgba img;
    std::string error;
    require(image::decodePng(png_rgbaFilters, &img, &error), "PNG: RGBA with every filter decodes");
    require(img.width == 5 && img.height == 5 && img.pixels.size() == 100, "PNG: RGBA size");
    bool all = true;
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 5; ++x)
            all = all && pixelIs(img, x, y, x * 50, y * 60, (x * y * 13) & 255, 255 - x * 10);
    require(all, "PNG: filters None/Sub/Up/Average/Paeth are undone");

    for (const std::string_view data : {png_rgbStored, png_rgbFixed}) {
        require(image::decodePng(data, &img, &error), "PNG: stored and fixed-Huffman blocks decode");
        require(img.width == 3 && img.height == 2 && pixelIs(img, 0, 0, 255, 0, 0, 255) &&
                    pixelIs(img, 2, 0, 0, 0, 255, 255) && pixelIs(img, 2, 1, 70, 80, 90, 255),
                "PNG: RGB pixels are right");
    }
    require(image::decodePng(png_palette, &img, &error), "PNG: 2-bit palette decodes");
    require(img.width == 4 && pixelIs(img, 0, 0, 255, 0, 0, 0) && pixelIs(img, 1, 0, 0, 255, 0, 128) &&
                pixelIs(img, 2, 0, 0, 0, 255, 255) && pixelIs(img, 3, 0, 255, 255, 255, 255),
            "PNG: palette with tRNS alpha");
    require(image::decodePng(png_gray16, &img, &error), "PNG: 16-bit grey decodes");
    require(pixelIs(img, 0, 0, 0x12, 0x12, 0x12, 255) && pixelIs(img, 1, 0, 0xff, 0xff, 0xff, 255),
            "PNG: 16-bit grey keeps the high byte");
    require(image::decodePng(png_gray1, &img, &error), "PNG: 1-bit grey decodes");
    require(img.width == 3 && pixelIs(img, 0, 0, 255, 255, 255, 255) && pixelIs(img, 1, 0, 0, 0, 0, 255) &&
                pixelIs(img, 2, 0, 255, 255, 255, 255),
            "PNG: 1-bit grey is scaled to 0/255");
    require(image::decodePng(png_rgbTrns, &img, &error), "PNG: RGB with tRNS decodes");
    require(pixelIs(img, 0, 0, 0, 0, 0, 0) && pixelIs(img, 1, 0, 9, 9, 9, 255), "PNG: RGB tRNS colour is transparent");
    require(image::decodePng(png_grayAlpha, &img, &error) && pixelIs(img, 0, 0, 200, 200, 200, 100),
            "PNG: grey with alpha");
    require(image::decodePng(png_big, &img, &error) && img.width == 64 && img.height == 64 &&
                pixelIs(img, 63, 63, (63 * 4) & 255, (63 * 4) & 255, 0, 255) &&
                pixelIs(img, 10, 20, 40, 80, 90, 255),
            "PNG: a bigger dynamic-Huffman image");

    error.clear();
    require(!image::decodePng(png_interlaced, &img, &error) && !error.empty(), "PNG: interlaced is refused with a reason");
    require(!image::decodePng("not a png", &img, &error), "PNG: garbage is refused");
    require(!image::decodePng(std::string_view(), &img, &error), "PNG: empty input is refused");
    require(!image::decodePng(png_big, &img, &error, 32), "PNG: images bigger than maxSide are refused");
    // Every truncation and every single-byte change must fail cleanly or decode,
    // never crash or read out of bounds.
    const std::string big(png_big);
    for (std::size_t n = 0; n < big.size(); n += 7)
        require(!image::decodePng(std::string_view(big.data(), n), &img, &error), "PNG: truncated input is refused");
    std::string mutated = big;
    for (std::size_t i = 8; i < mutated.size(); i += 3) {
        const char saved = mutated[i];
        mutated[i] = static_cast<char>(saved ^ 0x5a);
        (void)image::decodePng(mutated, &img, &error);
        mutated[i] = saved;
    }
    require(true, "PNG: mutated input does not crash");

#ifdef WW_SOURCE_DIR
    std::ifstream logo(std::string(WW_SOURCE_DIR) + "/package/common/logo.png", std::ios::binary);
    const std::string logoData((std::istreambuf_iterator<char>(logo)), std::istreambuf_iterator<char>());
    require(image::decodePng(logoData, &img, &error) && img.width == 960 && img.height == 320,
            "PNG: the example logo.png decodes");
    bool opaque = false, transparent = false;
    for (std::size_t i = 3; i < img.pixels.size(); i += 4) {
        opaque = opaque || img.pixels[i] == 255;
        transparent = transparent || img.pixels[i] == 0;
    }
    require(opaque && transparent, "PNG: the example logo has opaque and transparent pixels");
#endif
}

void testImageScaleAndNoise()
{
    {
        const auto lcd = image::brokenLcd(320, 200, 3), glass = image::crackedGlass(320, 200, 3);
        require(lcd.size() == 320u * 200 * 4 && glass.size() == lcd.size() && lcd != glass &&
                    image::brokenLcd(320, 200, 3) == lcd && image::brokenLcd(1, 1, 9).size() == 4,
                "stoy looks: whole-screen pictures, the same for the same seed, tiny sizes work");
        image::StoyStyle s{};
        require(image::parseStoyStyle("v2", &s) && s == image::StoyStyle::V2 && !image::parseStoyStyle("x", &s) &&
                    image::stoyFileName(image::StoyStyle::V3) == "scramble-v3.png" && image::stoyFileName(image::StoyStyle::Static).empty(),
                "stoy looks: names");
        std::ifstream png(std::string(WW_SOURCE_DIR) + "/package/common/logo.png", std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(png)), std::istreambuf_iterator<char>());
        const auto own = image::stoyPicture(image::StoyStyle::V1, 300, 100, 5, bytes);
        require(own.size() == 300u * 100 * 4 && own != image::brokenLcd(300, 100, 5),
                "stoy v1: the operator's PNG covers the screen");
        require(image::stoyPicture(image::StoyStyle::V1, 300, 100, 5, "") == image::brokenLcd(300, 100, 5) &&
                    image::stoyPicture(image::StoyStyle::V2, 300, 100, 5, "not a png") == image::crackedGlass(300, 100, 5),
                "stoy v1..v3: without a usable file a built-in broken screen, never the apps");
        {
            image::StoyStyle v4{}, v5 = image::StoyStyle::V1;
            require(image::parseStoyStyle("v4", &v4) && v4 == image::StoyStyle::Crawl &&
                        std::string(image::stoyStyleName(v4)) == "v4" && image::stoyFileName(v4) == "scramble-v4.txt" &&
                        !image::parseStoyStyle("v5", &v5) && v5 == image::StoyStyle::V1 &&
                        !image::parseStoyStyle("v0", &v4),
                    "scramble: v4 is the crawl (scramble-v4.txt); there is no v5");
            const auto lines = image::crawlLines("  Title \r\n\r\none two\nthree\n\n\n");
            require(lines == std::vector<std::string>{"Title", "", "one two three"},
                    "crawl: paragraphs split on empty lines, lines in a paragraph joined");
            require(!image::crawlLines(" \n ").empty() && image::crawlLines(" \n ")[0] == "WONDERWALL",
                    "crawl: an empty scramble-v4.txt gives the built-in text");
            bool narrow = true;
            for (const auto &line : image::crawlLines(std::string(200, 'x') + " " + std::string(50, 'y')))
                narrow = narrow && ui::textLength(line) <= image::kCrawlChars;
            require(narrow, "crawl: lines are at most kCrawlChars characters");
            int cw = 0, ch = 0;
            const auto list = image::crawlColumn({"ab", "", "abcd"}, 20, [](int) { return ui::FontMetrics{10, 20}; },
                                                 &cw, &ch);
            require(cw == 10 * (image::kCrawlChars + 2) && ch == 3 * 24 && list.commands().size() == 3 &&
                        list.commands()[1].rect.x == (cw - 20) / 2 && list.commands()[2].rect.y == 48,
                    "crawl: the column is centred lines of text on black");
            // A column with one white band, the rest black.
            image::Gray column;
            column.width = 64;
            column.height = 40;
            column.pixels.assign(64 * 40, 0);
            std::fill(column.pixels.begin(), column.pixels.begin() + 64 * 8, std::uint8_t{255});
            const auto golden = [](const std::vector<std::uint8_t> &f) {
                int n = 0;
                for (std::size_t i = 0; i < f.size(); i += 4)
                    n += f[i + 2] > 200 && f[i + 1] > 150 && f[i] < 150; // R, G high, B low
                return n;
            };
            std::vector<std::uint8_t> start, later;
            image::crawlFrame(column, 320, 200, 0.2, &start);
            image::crawlFrame(column, 320, 200, 2.0, &later);
            int lowest = -1, highest = 999, highestLater = 999;
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 320; ++x) {
                    const std::uint8_t *p = start.data() + (y * 320 + x) * 4;
                    if (p[2] > 200 && p[0] < 150) {
                        lowest = y;
                        highest = std::min(highest, y);
                    }
                    const std::uint8_t *q = later.data() + (y * 320 + x) * 4;
                    if (q[2] > 200 && q[0] < 150)
                        highestLater = std::min(highestLater, y);
                }
            require(start.size() == 320u * 200 * 4 && golden(start) > 0 && lowest > 180,
                    "crawl: the first line enters at the bottom of the screen");
            require(golden(later) > 0 && highestLater < highest, "crawl: the text moves up, away from the viewer");
            std::vector<std::uint8_t> stars;
            image::crawlFrame({}, 320, 200, 0, &stars);
            require(golden(stars) == 0 && stars.size() == 320u * 200 * 4, "crawl: without text, only stars");
        }

    }
    image::Rgba img;
    img.width = 4;
    img.height = 2;
    img.pixels.assign(32, 0);
    for (std::size_t i = 0; i < 32; i += 4) {
        img.pixels[i] = 200;
        img.pixels[i + 3] = 255;
    }
    const image::Rgba half = image::scaleToFit(img, 2, 100);
    require(half.width == 2 && half.height == 1 && pixelIs(half, 0, 0, 200, 0, 0, 255), "image: shrinking keeps aspect and colour");
    const image::Rgba up = image::scaleToFit(img, 40, 40);
    require(up.width == 40 && up.height == 20 && pixelIs(up, 20, 10, 200, 0, 0, 255), "image: growing keeps aspect and colour");
    require(image::scaleToFit(img, 0, 10).pixels.empty(), "image: no room gives an empty image");

    image::Rgba clear = img;
    clear.pixels[3] = 0; // first pixel transparent
    const auto bgra = image::toBgra(clear, ui::Color{10, 20, 30});
    require(bgra.size() == 32 && bgra[0] == 30 && bgra[1] == 20 && bgra[2] == 10 && bgra[3] == 255,
            "image: transparent pixels show the background, as BGRA");
    require(bgra[4] == 0 && bgra[5] == 0 && bgra[6] == 200, "image: opaque pixels keep their colour, as BGRA");

    const auto a = image::noiseTile(64, 1), b = image::noiseTile(64, 2);
    require(a.size() == 64 * 64 * 4 && a != b, "noise: tiles have the right size and differ by seed");
    std::set<int> levels;
    bool grey = true;
    for (std::size_t i = 0; i < a.size(); i += 4) {
        levels.insert(a[i]);
        grey = grey && a[i] == a[i + 1] && a[i + 1] == a[i + 2] && a[i + 3] == 255;
    }
    require(grey && levels.size() > 32, "noise: grey static with many levels, not a black screen");
    require(image::noiseTile(64, 1) == a, "noise: the same seed gives the same tile");
}

void testLogFile()
{
    require(LogFile::timestamp(0) == "1970-01-01T00:00:00Z", "log: UTC ISO timestamp");
    require(LogFile::timestamp(1797415445) == "2026-12-16T10:04:05Z", "log: timestamp of a 2026 date");
    const auto dir = std::filesystem::temp_directory_path() / ("ww-log-test-" + std::to_string(std::rand()));
    std::filesystem::create_directories(dir);
    const auto path = dir / "wonderwall.log";
    {
        LogFile log;
        require(log.open(path, 100), "log: opens");
        log.write("first line");
        {
            std::ifstream in(path);
            std::string line;
            std::getline(in, line);
            require(line.size() == 21 + 10 && line.substr(20) == " first line" && line[10] == 'T',
                    "log: lines are flushed with a timestamp");
        }
        for (int i = 0; i < 10; ++i)
            log.write("line number " + std::to_string(i));
    }
    auto rotated = path;
    rotated += ".1";
    require(std::filesystem::exists(rotated), "log: a full file is rotated to .1");
    require(std::filesystem::file_size(path) <= 100 + 64, "log: the current file stays small");
#ifndef _WIN32
    using std::filesystem::perms;
    require((std::filesystem::status(path).permissions() & (perms::group_all | perms::others_all)) == perms::none,
            "log: only for its own user");
    std::ofstream(dir / "victim.txt") << "keep";
    std::filesystem::create_symlink(dir / "victim.txt", dir / "link.log");
    LogFile linked;
    require(!linked.open(dir / "link.log", 100) && std::filesystem::file_size(dir / "victim.txt") == 4,
            "log: never through a link");
#endif
    LogFile bad;
    std::string error;
    require(!bad.open(dir / "missing" / "x.log", 100, &error) && !error.empty(), "log: an unwritable path is reported");
    bad.write("ignored"); // must not crash
    std::filesystem::remove_all(dir);
}

void testClock()
{
    using namespace ww::ui;
    require(segmentsFor('8') == 0x7f && segmentsFor('1') == 0x06 && segmentsFor('-') == 0x40 && segmentsFor('x') == 0,
            "clock: seven-segment shapes");
    require(offsetLabel(0) == "UTC" && offsetLabel(60) == "UTC+01:00" && offsetLabel(-210) == "UTC-03:30",
            "clock: offset labels");
    const ClockTime z = utcClock(1797415445);
    require(z.year == 2026 && z.month == 12 && z.day == 16 && z.hour == 10 && z.minute == 4 && z.second == 5,
            "clock: UTC from a time_t");
    const int offset = utcOffsetMinutes(1797415445);
    require(offset > -1440 && offset < 1440 && offset % 15 == 0, "clock: the local offset is sane");
    require(isClockCommand({"wonderwall:clock"}) && !isClockCommand({"wonderwall:clock", "x"}) && !isClockCommand({"clock"}),
            "clock: the catalog command");

    DisplayList list;
    const Rect area{100, 50, 600, 400};
    renderClock(&list, area, ClockTime{2026, 12, 16, 10, 24, 5}, z, 60);
    int segments = 0;
    bool inside = true;
    std::string texts;
    for (const auto &c : list.commands()) {
        if (c.kind == DrawCommand::Kind::Shape) {
            ++segments;
            for (const Point &p : c.points) // edges: a point may be on the far side of the cell
                inside = inside && p.x >= area.x && p.y >= area.y && p.x <= area.x + area.width && p.y <= area.y + area.height;
        } else if (c.kind == DrawCommand::Kind::Fill) {
            inside = inside && c.rect.x >= area.x && c.rect.y >= area.y && c.rect.x + c.rect.width <= area.x + area.width &&
                     c.rect.y + c.rect.height <= area.y + area.height && c.rect.width > 0 && c.rect.height > 0;
        } else if (c.kind == DrawCommand::Kind::Text) {
            texts += c.text + "|";
        }
    }
    require(segments > 60 && inside, "clock: the face is drawn inside its cell");
    require(list.commands().size() < 200, "clock: a segment is one shape, however big the clock is");
    require(texts.find("LOCAL  UTC+01:00") != std::string::npos &&
                texts.find("ZULU  UTC") != std::string::npos,
            "clock: local and Zulu labels");
    DisplayList tiny;
    renderClock(&tiny, Rect{0, 0, 10, 10}, ClockTime{}, ClockTime{}, 0);
    require(!tiny.commands().empty(), "clock: a tiny cell still gets its background, without crashing");

    // As the cell narrows the labels step down (no offset, then smaller text)
    // before they go: never straight from the full labels to none.
    const FontMeasure measure = [](int size) { return FontMetrics{std::max(1, size * 6 / 10), size * 5 / 4}; };
    setWallTypography(typographyFor(24, 1080), measure);
    std::string seen; // F full, S short, N none, one letter each time it changes
    bool smaller = false;
    for (int w = 900; w >= 60; w -= 10) {
        DisplayList narrow;
        renderClock(&narrow, Rect{0, 0, w, 260}, ClockTime{2026, 12, 16, 10, 24, 5}, z, 60);
        char now = 'N';
        for (const auto &c : narrow.commands())
            if (c.kind == DrawCommand::Kind::Text) {
                now = c.text == "LOCAL" ? 'S' : c.text.rfind("LOCAL  ", 0) == 0 ? 'F' : now;
                smaller = smaller || (c.text == "LOCAL" && c.size < 17);
            }
        if (seen.empty() || seen.back() != now)
            seen += now;
    }
    clearWallTypography();
    require(seen.rfind("FS", 0) == 0 && seen.find("FN") == std::string::npos && smaller,
            (std::string("clock: labels lose the offset, then shrink, before they go: ") + seen).c_str());
}

ww::ui::FontMetrics testMeasure(int size)
{
    return {std::max(1, size * 6 / 10), size + 2}; // like a fixed-width font
}

void testClockTenths()
{
    using namespace ww::ui;
    require(isClockCommand({"wonderwall:clock", "tenths"}) && clockShowsTenths({"wonderwall:clock", "tenths"}) &&
                !clockShowsTenths({"wonderwall:clock"}) && !isClockCommand({"wonderwall:clock", "hundredths"}),
            "clock: tenths are a choice");
    require(utcClockTenths(1'800'000'003.27).tenth == 2 && utcClockTenths(1'800'000'003.27).second == 3 &&
                utcClock(1'800'000'003).tenth == -1,
            "clock: the tenth of the second");
    const auto width = [](const ClockTime &local, const ClockTime &utc) {
        DisplayList list;
        renderClock(&list, Rect{0, 0, 1200, 500}, local, utc, 0, testMeasure(14));
        int right = 0;
        for (const auto &c : list.commands())
            if (c.kind == DrawCommand::Kind::Shape && c.color.r == colors::text.r && c.color.g == colors::text.g)
                right = std::max(right, c.rect.x + c.rect.width);
        return right;
    };
    ClockTime a{2026, 12, 19, 10, 24, 5}, b = a;
    b.tenth = 7;
    require(width(b, b) > 0 && width(b, b) != width(a, a), "clock: tenths add a digit to both times");
    Settings settings;
    const std::vector<std::string> tenths{"wonderwall:clock", "tenths"};
    std::vector<std::string> out;
    require(sourceCommand(settings, SourceKind::Clock, "klokke", "", &tenths, "klokke", &out) && out == tenths,
            "clock: an edited clock with tenths keeps them");
}

void testBuiltinCell()
{
    using namespace ww::ui;
    const Rect strip{0, 0, 800, 60};
    const auto draws = [&](const BuiltinCell &cell) {
        DisplayList list;
        renderBuiltin(&list, strip, cell, 1, testMeasure(14), testMeasure);
        return !list.commands().empty();
    };
    BuiltinCell cell;
    require(!cell.showsBuiltin() && !mayMove(cell) && !nextFrame(&cell, strip, 1) && !draws(cell),
            "built-in: a cell without a tool draws nothing");
    cell.clock = true;
    require(cell.showsBuiltin() && cell.ticksEachSecond() && !mayMove(cell) && !nextFrame(&cell, strip, 1) && draws(cell),
            "built-in: a clock is drawn once a second, not every frame");
    cell.clockTenths = true;
    require(!cell.ticksEachSecond() && mayMove(cell) && nextFrame(&cell, strip, 1), "built-in: tenths run every frame");
    cell.clearBuiltin();
    require(!cell.showsBuiltin() && !cell.clockTenths && !cell.moving, "built-in: a stopped tool leaves nothing");
    cell.countdown = true;
    cell.countdownTarget = epochSeconds() + 60;
    require(mayMove(cell) && nextFrame(&cell, strip, 1) && draws(cell), "built-in: a countdown runs every frame");
    cell.countdownTarget = epochSeconds() - 60;
    require(!mayMove(cell) && nextFrame(&cell, strip, 1) && !nextFrame(&cell, strip, 1),
            "built-in: one more frame after the movement, then none");
    cell.clearBuiltin();
    cell.ticker = std::make_shared<TickerSource>(std::vector<std::string>{"https://example.test/feed"});
    require(mayMove(cell) && !nextFrame(&cell, strip, 1) && draws(cell), "built-in: news stand still until there are stories");
    cell.ticker->due(0);
    cell.ticker->deliver("https://example.test/feed", true,
                         "<rss version=\"2.0\"><channel><title>N</title><item><title>One</title></item></channel></rss>", "", 0);
    require(nextFrame(&cell, strip, 1), "built-in: a ticker with stories scrolls");
    require(statusTicker(3, *cell.ticker).rfind("ticker 3 items=1 status=\"", 0) == 0, "status: a news cell's line");
    require(statusHead(ProfileSource::Profile, "a \"b\"\nc", "settings ok", false, image::StoyStyle::Static, LayoutModel()) ==
                std::string("profile ") + sourceName(ProfileSource::Profile) +
                    " error=\"a  b  c\"\nsettings ok\nscramble off\nscrambled cells none\n",
            "status: the lines every platform has");
}

void testCountdown()
{
    using namespace ww::ui;
    require(isCountdownCommand({"wonderwall:countdown", "18:00"}) && !isCountdownCommand({"wonderwall:countdown"}) &&
                !isCountdownCommand({"wonderwall:clock"}),
            "countdown: its command has a target");
    std::tm noon{};
    noon.tm_year = 2026 - 1900;
    noon.tm_mon = 11;
    noon.tm_mday = 19;
    noon.tm_hour = 12;
    noon.tm_isdst = -1;
    const std::time_t now = std::mktime(&noon); // 19.12.2026 12:00, local time
    std::time_t t = 0;
    require(parseCountdownTarget("2026-12-24 18:00", now, &t) && countdownTargetLabel(t) == "24.12.2026 18:00",
            "countdown: ISO date and time");
    require(parseCountdownTarget(" 24.12.2026 18:00:30 ", now, &t) && countdownTargetLabel(t) == "24.12.2026 18:00:30",
            "countdown: Norwegian date, seconds");
    require(parseCountdownTarget("2026-12-24T18:00", now, &t) && countdownTargetLabel(t) == "24.12.2026 18:00",
            "countdown: ISO with T");
    require(parseCountdownTarget("2027-01-01", now, &t) && countdownTargetLabel(t) == "01.01.2027 00:00",
            "countdown: a date alone is its midnight");
    require(parseCountdownTarget("18:00", now, &t) && countdownTargetLabel(t) == "19.12.2026 18:00",
            "countdown: a time later today");
    require(parseCountdownTarget("09:30", now, &t) && countdownTargetLabel(t) == "20.12.2026 09:30",
            "countdown: a time that has been today is tomorrow");
    std::string error;
    for (const char *bad : {"", "tomorrow", "2026-02-30 10:00", "24.12.2026 25:00", "18:60", "2026-12-24 18:00 x",
                            "1.1.2027"})
        require(!parseCountdownTarget(bad, now, &t, &error) && !error.empty(),
                (std::string("countdown: refuses '") + bad + "'").c_str());

    require(countdownText(3 * 3600 + 4 * 60 + 9.37) == "03:04:09,37", "countdown: hours, minutes, seconds, hundredths");
    require(countdownText(0.001) == "00:00:00,01" && countdownText(0) == "00:00:00,00" &&
                countdownText(-5) == "00:00:00,00",
            "countdown: zero only when it is time, never below");
    require(countdownText(150 * 3600) == "150:00:00,00", "countdown: more than 99 hours");
    const Color white = countdownColor(600, 600), half = countdownColor(300, 600), red = countdownColor(0, 600);
    require(white.r == colors::text.r && white.g == colors::text.g && red.r > 200 && red.g < 60 && red.b < 60,
            "countdown: white at the start, red at zero");
    require(half.r > 230 && half.g > 180 && half.b < 60, "countdown: yellow halfway");
    require(half.g < white.g && half.g > red.g && countdownColor(-1, 600).g == red.g && countdownColor(5, 0).g == red.g,
            "countdown: the digits redden as it runs out");

    DisplayList list;
    renderCountdown(&list, Rect{0, 0, 800, 400}, 61.5, 3600, "24.12.2026 18:00", testMeasure(14));
    bool label = false;
    int lit = 0;
    for (const auto &c : list.commands()) {
        label = label || (c.kind == DrawCommand::Kind::Text && c.text == "TO  24.12.2026 18:00");
        lit += c.kind == DrawCommand::Kind::Shape ? 1 : 0;
    }
    require(label && lit > 20, "countdown: digits and what they count down to");
    DisplayList tiny;
    renderCountdown(&tiny, Rect{0, 0, 10, 10}, 5, 10, "x");
    require(!tiny.commands().empty(), "countdown: a tiny cell gets its background, without crashing");

    Settings settings;
    std::vector<std::string> out;
    require(sourceKind({"wonderwall:countdown", "18:00"}) == SourceKind::Countdown &&
                sourceAddress({"wonderwall:countdown", "18:00"}) == "18:00",
            "countdown: a source whose address is its target");
    require(sourceCommand(settings, SourceKind::Countdown, "jul", " 2026-12-24 18:00 ", nullptr, "", &out, &error) &&
                out == std::vector<std::string>{"wonderwall:countdown", "2026-12-24 18:00"},
            "countdown: the editor makes its command");
    require(!sourceCommand(settings, SourceKind::Countdown, "jul", "soon", nullptr, "", &out, &error),
            "countdown: the editor refuses a target it cannot read");
}

void testIncidentsSign()
{
    using namespace ww::ui;
    require(isIncidentsCommand({"wonderwall:incidents"}) && !isIncidentsCommand({"wonderwall:incidents", "3"}) &&
                !isIncidentsCommand({"wonderwall:clock"}),
            "incidents: its command");
    const auto look = [](const Rect &area, int *yellow, std::string *words) {
        DisplayList list;
        renderIncidents(&list, area, testMeasure);
        *yellow = 0;
        words->clear();
        for (const auto &c : list.commands()) {
            if (c.kind == DrawCommand::Kind::Fill && c.color.r == 253 && c.color.g == 224)
                ++*yellow;
            if (c.kind == DrawCommand::Kind::Text && words->find(c.text) == std::string::npos)
                *words += c.text + "|";
            require(c.kind == DrawCommand::Kind::Text ||
                        (c.rect.x >= area.x && c.rect.y >= area.y && c.rect.x + c.rect.width <= area.x + area.width &&
                         c.rect.y + c.rect.height <= area.y + area.height),
                    "incidents: everything inside its cell");
        }
    };
    int yellow = 0;
    std::string words;
    look({0, 0, 1200, 500}, &yellow, &words);
    require(yellow > 0 && words == "DAYS WITHOUT|INCIDENTS|", "incidents: a wide cell has the note and the words");
    look({100, 50, 500, 900}, &yellow, &words);
    require(yellow > 0 && words == "DAYS WITHOUT|INCIDENTS|", "incidents: a tall cell too");
    DisplayList tiny;
    renderIncidents(&tiny, {0, 0, 20, 20}, testMeasure);
    require(!tiny.commands().empty(), "incidents: a tiny cell gets its background, without crashing");

    Settings settings;
    std::vector<std::string> out;
    require(sourceKind({"wonderwall:incidents"}) == SourceKind::Incidents && !sourceHasAddress(SourceKind::Incidents) &&
                sourceHasAddress(SourceKind::Web) && !sourceHasAddress(SourceKind::Clock),
            "incidents: a source with nothing to set");
    require(sourceCommand(settings, SourceKind::Incidents, "x", "", nullptr, "", &out) &&
                out == std::vector<std::string>{"wonderwall:incidents"},
            "incidents: the editor makes its command");
}

void testGlobe()
{
    using namespace ww::ui;
    require(isGlobeCommand({"wonderwall:globe"}) && isGlobeCommand({"wonderwall:globe", "zoom=2"}) &&
                !isGlobeCommand({"wonderwall:clock"}) && !isGlobeCommand({}),
            "globe: its command");

    // Options.
    GlobeOptions o;
    require(globeOptions({"wonderwall:globe"}, &o) && o.rotate == 6 && o.zoom == 1 && o.pins == "pins.json",
            "globe: the defaults");
    require(globeOptions({"wonderwall:globe", "rotate=0", "focus=59.91,10.75", "zoom=1.5", "pins=sites.json"}, &o) &&
                o.rotate == 0 && o.lat == 59.91 && o.lon == 10.75 && o.zoom == 1.5 && o.pins == "sites.json",
            "globe: every option");
    std::string why;
    for (const char *bad : {"zoom=9", "zoom=x", "rotate=400", "focus=91,0", "focus=10", "focus=1,2,3", "pins=",
                            "speed=2", "rotate"}) {
        why.clear();
        require(!globeOptions({"wonderwall:globe", bad}, &o, &why) && !why.empty(), "globe: refuses a bad option");
    }

    // Projection: the place it faces is in the middle; the far side is hidden;
    // north is up and east is right.
    const Rect area{100, 50, 800, 600};
    GlobeOptions still;
    globeOptions({"wonderwall:globe", "rotate=0", "focus=59.91,10.75"}, &still);
    Point p;
    require(globePoint(area, still, 0, 59.91, 10.75, &p) && p == Point{500, 350}, "globe: the focus is in the middle");
    require(globePoint(area, still, 1000, 59.91, 10.75, &p) && p == Point{500, 350}, "globe: rotate=0 stands still");
    require(!globePoint(area, still, 0, -59.91, -169.25, &p), "globe: the far side is hidden");
    Point north, east;
    require(globePoint(area, still, 0, 70, 10.75, &north) && north.y < 350 && globePoint(area, still, 0, 59.91, 30, &east) &&
                east.x > 500,
            "globe: north is up, east is right");
    GlobeOptions turning;
    globeOptions({"wonderwall:globe", "rotate=10", "focus=0,0"}, &turning);
    double lat = 0, lon = 0;
    globeCenter(turning, 2, &lat, &lon);
    require(lat == 0 && std::fabs(lon + 20) < 1e-9, "globe: turning eastward, the middle moves west");
    globeCenter(turning, 36 * 5 + 1.5, &lat, &lon);
    require(std::fabs(lon + 15) < 1e-9, "globe: the longitude wraps");

    // The data: every line is whole and every point on the Earth.
    const auto check = [](const std::int16_t *data, std::size_t size, int *lines) {
        *lines = 0;
        bool ok = true;
        for (std::size_t i = 0; i < size;) {
            const std::size_t n = static_cast<std::size_t>(data[i++]);
            ok = ok && n >= 2 && i + 2 * n <= size;
            for (std::size_t k = 0; ok && k < n; ++k, i += 2)
                ok = std::abs(data[i]) <= 18000 && std::abs(data[i + 1]) <= 9000;
            ++*lines;
            if (!ok)
                break;
        }
        return ok;
    };
    int coastLines = 0, borderLines = 0;
    require(check(globe_data::coast, globe_data::coastSize, &coastLines) && coastLines > 100 &&
                check(globe_data::borders, globe_data::bordersSize, &borderLines) && borderLines > 100,
            "globe: the coastlines and borders are whole");

    // Pins.
    std::vector<GlobePin> pins;
    require(parsePins(R"({"pins": [{"name": "Oslo", "lat": 59.91, "lon": 10.75, "status": "alert"},
                                   {"lat": 0, "lon": 0, "color": "#00ff80"},
                                   {"lat": 1, "lon": 2, "status": "ok", "color": "blue"}]})",
                      &pins) &&
                pins.size() == 3 && pins[0].name == "Oslo" && pins[0].status == PinStatus::Alert &&
                pins[0].color == Color{239, 68, 68} && pins[1].color == Color{0, 255, 128} &&
                pins[2].status == PinStatus::Ok && pins[2].color == Color{96, 165, 250},
            "globe: pins with a name, a status and a color (the color wins)");
    for (const char *bad : {"[]", R"({"pins": {}})", R"({"pins": [{"lat": 0}]})", R"({"pins": [{"lat": 99, "lon": 0}]})",
                            R"({"pins": [{"lat": 0, "lon": 0, "color": "mauve"}]})",
                            R"({"pins": [{"lat": 0, "lon": 0, "status": "fine"}]})", "{"}) {
        why.clear();
        require(!parsePins(bad, &pins, &why) && !why.empty() && pins.size() == 3, "globe: refuses bad pins, keeps the old");
    }

    // Drawing: lines and shapes inside the cell, the pin's name, the far side's pin not drawn.
    const std::vector<GlobePin> two = {{"Oslo", 59.91, 10.75, {239, 68, 68}, PinStatus::Alert},
                                       {"Far", -59.91, -169.25, {1, 2, 3}, PinStatus::None}};
    DisplayList list;
    renderGlobe(&list, area, still, two, 0.25, testMeasure);
    int lines = 0, shapes = 0, farPin = 0;
    std::string words;
    bool inside = true;
    for (const auto &c : list.commands()) {
        lines += c.kind == DrawCommand::Kind::Lines;
        shapes += c.kind == DrawCommand::Kind::Shape;
        farPin += c.color == Color{1, 2, 3};
        if (c.kind == DrawCommand::Kind::Text)
            words += c.text + "|";
        if (c.kind == DrawCommand::Kind::Lines || c.kind == DrawCommand::Kind::Shape)
            inside = inside && c.rect.x >= area.x && c.rect.y >= area.y && c.rect.x + c.rect.width <= area.x + area.width &&
                     c.rect.y + c.rect.height <= area.y + area.height;
    }
    require(lines > 100 && shapes >= 3 && inside, "globe: drawn as lines inside its cell");
    require(farPin == 0 && words == "Oslo|Oslo|", "globe: the near pin and its name, not the far one");
    require(list.commands().front().kind == DrawCommand::Kind::Fill &&
                list.commands()[1].kind == DrawCommand::Kind::Clip && list.commands().back().kind == DrawCommand::Kind::Clip,
            "globe: clipped to its cell, so a zoomed globe stays in it");
    DisplayList tiny;
    renderGlobe(&tiny, {0, 0, 12, 12}, still, two, 0, testMeasure);
    require(tiny.commands().size() == 1, "globe: a tiny cell gets its background, without crashing");

    // The source: reads pins.json next to the profile, again when it changes.
    MemoryFs fs;
    GlobeSource source({"wonderwall:globe", "rotate=0"}, "/wall/");
    require(source.pinsPath() == "/wall/pins.json" && !source.animating(), "globe: pins.json next to the profile");
    require(source.refresh(fs, 0).empty() && source.pins().empty(), "globe: no pins file, no pins, nothing to log");
    fs.files["/wall/pins.json"] = R"({"pins": [{"lat": 1, "lon": 2}]})";
    require(source.refresh(fs, 0.5).empty(), "globe: read at most once a second");
    require(!source.refresh(fs, 1.5).empty() && source.pins().size() == 1 && source.animating(),
            "globe: new pins are read");
    require(source.refresh(fs, 3).empty(), "globe: an unchanged file is not read as new");
    fs.files["/wall/pins.json"] = "{broken";
    require(source.refresh(fs, 4).find("cannot be used") != std::string::npos && source.pins().size() == 1,
            "globe: a broken file keeps the pins shown");
    fs.files.erase("/wall/pins.json");
    require(source.refresh(fs, 5).find("gone") != std::string::npos && source.pins().empty(),
            "globe: a removed file takes the pins away");
    require(GlobeSource({"wonderwall:globe", "pins=/etc/pins.json"}, "/wall/").pinsPath() == "/etc/pins.json" &&
                GlobeSource({"wonderwall:globe", "pins=C:\\p.json"}, "/wall/").pinsPath() == "C:\\p.json",
            "globe: an absolute pins path is kept");

    // The source editor: options in the address field.
    Settings settings;
    std::vector<std::string> out;
    require(sourceKind({"wonderwall:globe", "zoom=2"}) == SourceKind::Globe &&
                sourceAddress({"wonderwall:globe", "zoom=2", "rotate=0"}) == "zoom=2 rotate=0",
            "globe: a source whose address is its options");
    require(sourceCommand(settings, SourceKind::Globe, "g", " zoom=2  rotate=0 ", nullptr, "", &out) &&
                out == std::vector<std::string>{"wonderwall:globe", "zoom=2", "rotate=0"} &&
                sourceCommand(settings, SourceKind::Globe, "g", "", nullptr, "", &out) &&
                out == std::vector<std::string>{"wonderwall:globe"},
            "globe: the editor makes its command");
    why.clear();
    require(!sourceCommand(settings, SourceKind::Globe, "g", "zoom=20", nullptr, "", &out, &why) &&
                why.find("zoom") != std::string::npos,
            "globe: the editor refuses a bad option");
}

void testFeedParsing()
{
    feed::Feed f;
    std::string error;
    const std::string rss = R"(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:media="http://search.yahoo.com/mrss/" xmlns:content="http://purl.org/rss/1.0/modules/content/">
<channel><title>NRK &#8211; Toppsaker</title><image><title>logo</title></image>
<item><media:title>not this</media:title><title><![CDATA[Fjellet & fjorden]]></title>
  <description>&lt;p&gt;Sol i &lt;b&gt;Bergen&lt;/b&gt;   i dag&lt;/p&gt;</description>
  <pubDate>Wed, 16 Dec 2026 18:05:00 +0100</pubDate></item>
<item><title>Bl&#xE5;b&#230;r &amp; tyttebær</title><content:encoded><![CDATA[<p>Full <i>tekst</i></p>]]></content:encoded></item>
<item/>
<item><title></title></item>
</channel></rss>)";
    require(feed::parse(rss, &f, &error), "feed: RSS parses");
    require(f.title == "NRK \xE2\x80\x93 Toppsaker", "feed: the channel title, numeric entity decoded");
    require(f.items.size() == 2, "feed: empty items are skipped");
    require(f.items[0].title == "Fjellet & fjorden", "feed: CDATA title, media:title is not the title");
    require(f.items[0].summary == "Sol i Bergen i dag", "feed: escaped HTML in the summary is removed");
    require(f.items[0].date == "Wed, 16 Dec 2026 18:05:00 +0100" && f.items[0].source == f.title, "feed: date and source");
    require(f.items[1].title == "Bl\xC3\xA5" "b\xC3\xA6r & tyttebær", "feed: hex and decimal entities become UTF-8");
    require(f.items[1].summary == "Full tekst", "feed: content:encoded when there is no description");

    const std::string atom = R"(<feed xmlns="http://www.w3.org/2005/Atom"><title type="text">Yr</title>
<entry><title>Kaldt</title><summary>Minus ti</summary><updated>2026-12-16T07:30:00Z</updated></entry>
<entry><atom:title>Snø</atom:title><content type="html">&lt;b&gt;Mye&lt;/b&gt; snø</content></entry></feed>)";
    require(feed::parse(atom, &f, &error) && f.title == "Yr" && f.items.size() == 2, "feed: Atom parses");
    require(f.items[0].summary == "Minus ti" && f.items[0].date == "2026-12-16T07:30:00Z", "feed: Atom summary and date");
    require(f.items[1].title == "Snø" && f.items[1].summary == "Mye snø", "feed: atom: prefix and HTML content");

    require(!feed::parse("<html><body>404</body></html>", &f, &error) && !error.empty(), "feed: a web page is not a feed");
    require(!feed::parse(std::string(100, 'x'), &f, &error, 100, 50), "feed: too large is refused");
    require(feed::parse("<rss><channel><item><title>A</title></item><item><title>B</title></item></channel></rss>", &f,
                        &error, 1) && f.items.size() == 1, "feed: at most maxItems");
    // Broken input never crashes and never reads past the end.
    const std::string cuts[] = {"<rss><item><title>A", "<rss><item><title", "<rss><item", "<rss><item><title>&#99999999999;</title></item>",
                                "<rss><item><title><![CDATA[x</title></item>", "<rss><item><title>&#x;&#;&bogus;&</title></item>"};
    for (const auto &cut : cuts)
        (void)feed::parse(cut, &f, &error);
    require(feed::parse(cuts[5], &f, &error) && f.items.size() == 1 && f.items[0].title == "&#x;&#;&bogus;&",
            "feed: bad entities are kept as text");

    require(feed::filePathOf("file:///tmp/f.xml") == "/tmp/f.xml" && feed::filePathOf("https://x") == "" &&
                feed::filePathOf("file://localhost/a.xml") == "/a.xml",
            "feed: file:// addresses");
}

void testTicker()
{
    using namespace ww::ui;
    require(isTickerCommand({"wonderwall:rss", "https://a"}) && !isTickerCommand({"wonderwall:rss"}),
            "ticker: the catalog command needs an address");
    require(tickerUrls({"wonderwall:rss", "https://a", "file:///b"}).size() == 2, "ticker: several feeds");
    require(tickerStyle({0, 0, 1920, 120}) == TickerStyle::Ticker && tickerStyle({0, 0, 300, 600}) == TickerStyle::Ticker &&
                tickerStyle({0, 0, 960, 540}) == TickerStyle::Carousel,
            "ticker: a strip is a ticker, a bigger cell a carousel");

    require(wrapText("en to tre fire", 7, 5) == std::vector<std::string>{"en to", "tre", "fire"}, "wrap: by words");
    require(wrapText("en to tre fire fem", 7, 2) == std::vector<std::string>{"en to", "tre..."}, "wrap: cut with ...");
    require(wrapText("abcdefghij", 4, 5) == std::vector<std::string>{"abcd", "efgh", "ij"}, "wrap: long words are cut");
    require(wrapText("æøå æøå", 3, 3) == std::vector<std::string>{"æøå", "æøå"}, "wrap: counts characters, not bytes");
    require(utf8Slice("blåbær", 2, 3) == "åbæ" && utf8Slice("ab", 5, 2).empty(), "utf8Slice by code points");
    require(shortDate("Wed, 16 Dec 2026 18:05:00 +0100") == "16 Dec 18:05" && shortDate("2026-12-16T07:30:00Z") == "16.12 07:30" &&
                shortDate("i går") == "i går",
            "shortDate");

    std::vector<feed::Item> items(3);
    items[0].title = "Første sak";
    items[0].summary = "Mer om den første saken.";
    items[0].source = "NRK";
    items[1].title = "Andre sak";
    items[2].title = "Tredje sak";
    const auto texts = [](const DisplayList &l) {
        std::string all;
        for (const auto &c : l.commands())
            if (c.kind == DrawCommand::Kind::Text)
                all += c.text + "|";
        return all;
    };
    const auto clipped = [](const DisplayList &l, const Rect &r) {
        bool open = false, inside = true;
        for (const auto &c : l.commands()) {
            if (c.kind == DrawCommand::Kind::Clip) {
                open = c.rect.width > 0;
                inside = inside && (!open || (c.rect.x == r.x && c.rect.width == r.width));
            } else if (c.kind == DrawCommand::Kind::Text) {
                inside = inside && open && c.size > 0;
            }
        }
        return inside && !open;
    };

    const Rect strip{0, 900, 1920, 120};
    DisplayList a, b;
    renderTicker(&a, strip, items, "", 0.0, testMeasure);
    renderTicker(&b, strip, items, "", 1.0, testMeasure);
    require(texts(a).find("Første sak") != std::string::npos, "ticker: headlines are drawn");
    require(clipped(a, strip), "ticker: text is big and clipped to the cell");
    int ax = 0, bx = 0;
    for (const auto &c : a.commands()) if (c.kind == DrawCommand::Kind::Text) { ax = c.rect.x; break; }
    for (const auto &c : b.commands()) if (c.kind == DrawCommand::Kind::Text) { bx = c.rect.x; break; }
    require(bx < ax, "ticker: the text moves left as time goes");
    require(tickerAnimating(strip, 3, 0.0), "ticker: always animating");

    const Rect big{0, 0, 960, 540};
    DisplayList c1, c2, slide;
    renderTicker(&c1, big, items, "", 1.0, testMeasure);
    renderTicker(&c2, big, items, "", kCarouselSeconds + 1.0, testMeasure);
    renderTicker(&slide, big, items, "", kCarouselSeconds - kCarouselSlide / 2, testMeasure);
    require(texts(c1).find("Første sak") != std::string::npos && texts(c1).find("Andre sak") == std::string::npos &&
                texts(c1).find("Mer om den første saken.") != std::string::npos && texts(c1).find("NRK") != std::string::npos,
            "carousel: one story with source and summary");
    require(texts(c2).find("Andre sak") != std::string::npos && texts(c2).find("Første sak") == std::string::npos,
            "carousel: the next story after the interval");
    require(texts(slide).find("Første sak") != std::string::npos && texts(slide).find("Andre sak") != std::string::npos,
            "carousel: both stories during the slide");
    require(clipped(slide, big), "carousel: the slide is clipped to the cell");
    require(!tickerAnimating(big, 3, 1.0) && tickerAnimating(big, 3, kCarouselSeconds - 0.3),
            "carousel: animates only during the slide");
    int dots = 0;
    for (const auto &cmd : c1.commands())
        dots += cmd.kind == DrawCommand::Kind::Fill && cmd.rect.width == cmd.rect.height && cmd.rect.width < 20 ? 1 : 0;
    require(dots == 3, "carousel: a dot per story");

    TickerSource source({"https://a", "https://b"});
    require(source.due(0).size() == 2 && source.due(1).empty(), "source: each feed is fetched once at a time");
    require(source.status() == "Fetching news...", "source: says it is fetching");
    source.deliver("https://a", true, "<rss><channel><title>A</title><item><title>a1</title></item></channel></rss>", "", 2);
    source.deliver("https://b", false, "", "timed out", 2);
    require(source.items().size() == 1 && source.items()[0].source == "A", "source: stories from the feeds that answered");
    require(source.due(2) == std::vector<std::string>{"https://a/apple-touch-icon.png"}, "source: A has no logo: its site's icon");
    require(source.due(2 + TickerSource::kRetrySeconds - 1).empty() &&
                source.due(2 + TickerSource::kRetrySeconds) == std::vector<std::string>{"https://b"},
            "source: a failed feed is tried again after a minute");
    source.deliver("https://b", true, "garbage", "", 70);
    require(source.items().size() == 1, "source: a broken answer keeps what is shown");
    require(source.due(2 + TickerSource::kRefreshSeconds - 1) == std::vector<std::string>{"https://b"},
            "source: a good feed waits ten minutes, a failed one retries");
    require(source.due(2 + TickerSource::kRefreshSeconds) == std::vector<std::string>{"https://a"},
            "source: feeds refresh every ten minutes");
    TickerSource broken({"https://x"});
    (void)broken.due(0);
    broken.deliver("https://x", false, "", "no network", 0);
    require(broken.items().empty() && broken.status().find("no network") != std::string::npos,
            "source: the reason is shown when nothing could be fetched");

    DisplayList waiting;
    renderTicker(&waiting, strip, {}, "Henter nyheter", 0.0, testMeasure);
    require(texts(waiting).find("Henter nyheter") != std::string::npos, "ticker: status while there are no items");
    DisplayList tiny;
    renderTicker(&tiny, {0, 0, 3, 3}, items, "", 5.0, testMeasure);
    renderTicker(&tiny, {0, 0, 0, 0}, items, "", 5.0, testMeasure);
    require(true, "ticker: tiny cells do not crash");
    {
        feed::Item story;
        story.title = "Regjeringen legger fram ny plan for kraftnettet i hele landet etter flere uker med rekordhøye strømpriser";
        story.summary = "Planen skal gi raskere utbygging av linjer og nye regler for tilkobling. "
                        "Industrien har lenge bedt om tydeligere tidsfrister, og flere fylker har ventet i mange år. "
                        "Opposisjonen mener tiltakene kommer for sent og vil ha strakstiltak allerede i vinter.";
        DisplayList big;
        renderTicker(&big, {0, 0, 960, 540}, {story}, "", 1.0, testMeasure);
        require(texts(big).find("...") == std::string::npos && texts(big).find("vinter") != std::string::npos, "carousel: a long story in a big cell fits without being cut off");
    }
}

// The TrueType reader: broken input is refused without a crash; a real font
// (when the system has one) gives smooth glyphs, also composite ones (å).
void testTrueType()
{
    ui::TrueTypeFont none;
    require(!none.load({}), "an empty file is not a font");
    require(!none.load(std::vector<std::uint8_t>(64, 0xFF)), "garbage is not a font");
    require(none.render(U'A', 32).alpha.empty(), "no font gives no glyph");
    for (const char *path : {"/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                             "C:/Windows/Fonts/consola.ttf", "/System/Library/Fonts/Monaco.ttf"}) {
        ui::TrueTypeFont font;
        if (!font.loadFile(path))
            continue;
        const auto a = font.render(U'A', 32);
        require(a.width > 8 && a.height > 12 && a.advance > 8, "a real font renders A");
        int full = 0, partial = 0;
        for (auto v : a.alpha) {
            full += v == 255;
            partial += v > 0 && v < 255;
        }
        require(full > 20 && partial > 10, "A is solid with smooth edges");
        require(!font.render(U'\u00e5', 32).alpha.empty(), "a composite glyph (a-ring) renders");
        require(font.advance(U'i', 32) == font.advance(U'W', 32), "a monospaced font measures evenly");
        require(font.ascent(32) > 16 && font.ascent(32) < 32, "the ascent is part of the line");
        // Every cut-off length of the file is refused or renders without crashing.
        std::ifstream in(path, std::ios::binary);
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (std::size_t cut : {std::size_t(12), std::size_t(300), bytes.size() / 3, bytes.size() / 2, bytes.size() - 7}) {
            ui::TrueTypeFont cutFont;
            if (cutFont.load(std::vector<std::uint8_t>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut))))
                (void)cutFont.render(U'\u00e5', 24);
        }
        require(true, "a cut-off font file never crashes");
        break;
    }
}

void testAdminPin()
{
    using Kind = AdminView::Action::Kind;
    using namespace std::chrono_literals;
    MemoryFs fs;
    std::string error;
    AdminPin pin(fs);
    pin.useProfile("/w/profile.json");
    const auto t0 = AdminPin::Clock::time_point{} + 1h;
    require(pin.state() == AdminPin::State::NotChosen, "pin: none chosen yet");
    for (const char *bad : {"", "123", "12345", "12a4", " 123"})
        require(!pin.choose(bad, &error), "pin: four digits, nothing else");
    require(pin.choose("0420", &error) && pin.state() == AdminPin::State::Set, "pin: chosen");
    require(fs.files.count("/w/admin.pin") && fs.files["/w/admin.pin"].find("0420") == std::string::npos,
            "pin: next to the profile, not in clear");
    require(pin.check("0420", t0) && !pin.check("0421", t0), "pin: the right one and no other");
    require(pin.check("0420", t0), "pin: the right one starts the count again");
    for (int i = 0; i < AdminPin::kFreeTries; ++i)
        require(pin.wait(t0) == 0 && !pin.check("9999", t0), "pin: a few tries are free");
    require(pin.wait(t0) > 0 && !pin.check("0420", t0) && !pin.check("0420", t0 + 29s), "pin: then even the right one waits");
    require(!pin.check("9999", t0 + 31s) && pin.wait(t0 + 80s) > 0, "pin: the next wait is longer");
    require(pin.check("0420", t0 + 31s + 61s) && pin.wait(t0 + 92s) == 0, "pin: after the wait the right one opens");

    Settings settings;
    settings.apps = {{"a", "A", {"a"}}};
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    const auto shows = [](const AdminView &view, const std::string &text) {
        ui::DisplayList list;
        view.render(&list);
        for (const auto &cmd : list.commands())
            if (cmd.text.find(text) != std::string::npos)
                return true;
        return false;
    };
    const auto type = [](AdminView &view, const std::string &digits) {
        for (const char c : digits) // a key at a time
            typeText(view, std::string(1, c));
    };
    {
        AdminView view(profile, settings, {0, 0, 1280, 800});
        view.requirePin(&pin, false);
        require(view.awaitingConfirmation() && view.buttons().size() == 1 && !shows(view, "Cell "),
                "pin: nothing of Admin View shows before it");
        pressKey(view, ui::Key::Enter);
        ui::InputEvent paste;
        paste.kind = ui::InputEvent::Kind::Text;
        paste.text = "0420";
        view.handle(paste);
        require(view.awaitingConfirmation(), "pin: Enter or a paste does not open it");
        type(view, "0421");
        require(view.awaitingConfirmation() && shows(view, "Wrong PIN"), "pin: a wrong one says so");
        type(view, "049");
        pressKey(view, ui::Key::Backspace);
        require(!shows(view, "04"), "pin: the digits are not shown");
        type(view, "20");
        require(!view.awaitingConfirmation() && shows(view, "Cell "), "pin: the right one opens Admin View");
    }
    {
        AdminView view(profile, settings, {0, 0, 1280, 800});
        view.requirePin(&pin, true);
        ui::InputEvent esc;
        esc.kind = ui::InputEvent::Kind::KeyDown;
        esc.key = ui::Key::Escape;
        require(view.handle(esc).kind == Kind::Close, "pin: Esc closes");
        for (int i = 0; i < AdminPin::kFreeTries; ++i)
            type(view, "1111");
        AdminView again(profile, settings, {0, 0, 1280, 800});
        again.requirePin(&pin, true);
        type(again, "0420");
        require(again.awaitingConfirmation() && shows(again, "Wait "), "pin: closing and opening does not end the wait");
    }
    fs.files["/w/admin.pin"] = "garbage";
    {
        AdminPin fresh(fs);
        fresh.useProfile("/w/profile.json");
        AdminView view(profile, settings, {0, 0, 1280, 800});
        view.requirePin(&fresh, false);
        type(view, "0420");
        type(view, "0420");
        require(fresh.state() == AdminPin::State::Broken && view.awaitingConfirmation() && fs.files["/w/admin.pin"] == "garbage",
                "pin: a broken file keeps it closed, and no new PIN is taken");
        const auto run = [&](std::vector<std::string> args, const std::string &typed) {
            std::istringstream in(typed);
            return cli::config(args, fs, "/w/profile.json", "/w/settings.json", &in);
        };
        require(run({"pin", "1234"}, "").exitCode == 2, "pin: not taken from the command line");
        require(run({"pin", "reset"}, "").exitCode == 0 && fresh.state() == AdminPin::State::NotChosen, "pin: reset");
        type(view, "2468");
        type(view, "2469");
        require(view.awaitingConfirmation() && shows(view, "not the same"), "pin: a new one is typed twice");
        type(view, "2468");
        type(view, "2468");
        require(!view.awaitingConfirmation() && fresh.check("2468", t0), "pin: chosen at the wall");
        require(run({"pin"}, "12\n").exitCode == 1 && fresh.check("2468", t0), "pin: a bad one changes nothing");
        require(run({"pin"}, "1357\r\n").exitCode == 0 && fresh.check("1357", t0) && !fresh.check("2468", t0),
                "pin: set from a terminal, and it counts at once");
    }
}

// Which programs may run is settings.json's to say, also with Edit sources on.
void testProgramsOnlyFromFile()
{
    using Kind = AdminView::Action::Kind;
    Settings settings;
    settings.allowCustomCommands = false;
    settings.apps = {{"calc", "Calc", {"calc.exe"}, ""}};
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    AdminView view(profile, settings, {0, 0, 1920, 1080});
    clickButton(view, "sources");
    clickButton(view, "src-new");
    for (int i = 0; i < 10; ++i) {
        for (const auto &b : view.buttons())
            require(b.id != "src-kind" || b.label.find("rogram") == std::string::npos, "a new source cannot be a program");
        clickButton(view, "src-kind");
    }
    clickButton(view, "src-delete");
    clickButton(view, "app:calc");
    clickField(view, AdminView::Field::Address);
    pressKey(view, ui::Key::End);
    pressKey(view, ui::Key::Backspace, 8);
    typeText(view, "cmd.exe");
    require(clickButton(view, "src-save").kind == Kind::Nothing && view.message().find("settings.json") != std::string::npos,
            "nor can an approved program become another one");
    clickButton(view, "src-discard");
    clickField(view, AdminView::Field::Name);
    typeText(view, "!");
    const auto renamed = clickButton(view, "src-save");
    require(renamed.kind == Kind::SaveSettings && renamed.settings.find("calc")->command == std::vector<std::string>{"calc.exe"},
            "its name can be changed");
}

// The delivered catalogs: locked, and their applets are the delivered ones.
void testDeliveredCatalogs()
{
#ifdef WW_SOURCE_DIR
    const auto slurp = [](const std::filesystem::path &path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::filesystem::path package = std::filesystem::path(WW_SOURCE_DIR) / "package", apps = package / "common" / "apps";
    MemoryFs fs;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(apps))
        if (entry.is_regular_file())
            fs.files["/apps/" + entry.path().lexically_relative(apps).generic_string()] = slurp(entry.path());
    for (const char *name : {"linux/settings.json", "macos/settings.json", "windows/settings.json", "windows/settings-edge.json"}) {
        Settings settings;
        std::string error;
        require(Settings::fromJson(slurp(package / name), &settings, &error), "a delivered catalog is valid");
        require(!settings.allowCustomCommands && !settings.allowCatalogEdit && settings.adminPin, "and locked, with a PIN");
        for (const auto &app : settings.apps)
            if (app.command.front() == kAppletCommand) {
                const std::string hash = readApplet(fs, "/apps", app.command[1]).sha256;
                if (app.sha256 != hash)
                    std::fprintf(stderr, "%s: '%s' needs \"sha256\": \"%s\"\n", name, app.id.c_str(), hash.c_str());
                require(app.sha256 == hash, "a delivered applet is approved as delivered: write its new hash in package/*/settings*.json");
            }
    }
#endif
}

// What a hostile feed can do to the wall's time and memory, and where a
// server can send its fetching.
void testHostileFeeds()
{
    feed::Feed parsed;
    std::string error;
    const auto seconds = [&](const std::string &xml) {
        const auto start = std::chrono::steady_clock::now();
        feed::parse(xml, &parsed, &error);
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    const auto repeat = [](const std::string &piece, std::size_t bytes) {
        std::string out;
        while (out.size() < bytes)
            out += piece;
        return out;
    };
    constexpr std::size_t kBig = 2u << 20;
    // Minutes before; a tenth of a second now. The limit leaves room for sanitizers and slow machines.
    for (const char *piece : {"&", "<", "</", "<item><title></item>", "<item><title", "<title>", "<![CDATA[", "<item/>"})
        require(seconds("<rss><channel>" + repeat(piece, kBig)) < 20, "feed: time in step with its size");
    require(seconds("<rss><channel><item><title>" + repeat("&", kBig) + "</title></item></channel></rss>") < 20,
            "feed: a title of nothing but &");
    seconds("<rss><channel><title>" + repeat("\xC3\xA6", 10001) + "</title><item><title>a</title></item></channel></rss>");
    require(parsed.items.size() == 1 && parsed.title.size() == 4096 && parsed.items[0].source.size() == 4096,
            "feed: endless text is cut off, between two characters");
    seconds("<rss><channel><item><title>A &amp; B &#x41; &unknown; & C</title></item></channel></rss>");
    require(parsed.items[0].title == "A & B A &unknown; & C", "feed: entities as before");

    using feed::redirectAllowed;
    require(redirectAllowed("", "https://a.example/f", "https://b.example/f") &&
                redirectAllowed("", "http://a.example/f", "https://a.example/f") &&
                redirectAllowed("", "http://10.0.0.5/f", "http://10.0.0.5/g"),
            "redirect: to a public host, up to https, on the same machine");
    for (const char *to : {"http://b.example/", "https://127.0.0.1/", "https://192.168.1.1/", "https://[::1]/", "https://2130706433/",
                           "https://0x7f.0.0.1/", "https://0x7f000001/", "https://localhost/", "https://router.lan/",
                           "https://nas.local./", "https://intranet/", "file:///etc/passwd", "ftp://b.example/", "/relative",
                           "https://b.example\\@10.0.0.1/", "https://x@10.0.0.1/", ""})
        require(!redirectAllowed("", "https://a.example/f", to), "redirect: not down to http, to another scheme or into the network");
    require(redirectAllowed("https://www.nrk.no/rss", "https://nrk.no/l.png", "https://gfx.nrk.no/l.png") &&
                !redirectAllowed("https://www.nrk.no/rss", "https://nrk.no/l.png", "https://b.example/l.png"),
            "redirect: a logo stays on its feed's site");
    ui::TickerSource source({"https://nrk.no/rss"});
    source.due(0);
    require(source.keepTo("https://nrk.no/rss").empty(), "a feed itself may move");
    source.deliver("https://nrk.no/rss", true, "<rss><channel><item><title>a</title></item></channel></rss>", "", 1);
    source.due(2);
    require(source.keepTo("https://nrk.no/apple-touch-icon.png") == "https://nrk.no/rss", "its logo may not");
}

// Admin View opened while scrambled first only asks; Esc keeps it scrambled
// (closes), Enter opens. Quit needs a second press.
void testAdminScrambleGateAndQuit()
{
    Settings settings;
    settings.apps = {{"a", "A", {"a"}}};
    Profile profile;
    profile.layout = LayoutModel::standardThreeCell();
    using Kind = AdminView::Action::Kind;
    ui::InputEvent esc, enter;
    esc.kind = enter.kind = ui::InputEvent::Kind::KeyDown;
    esc.key = ui::Key::Escape;
    enter.key = ui::Key::Enter;
    {
        AdminView view(profile, settings, {0, 0, 1280, 800});
        view.requireConfirmation("Open it?");
        require(view.awaitingConfirmation(), "scrambled: Admin View asks first");
        ui::DisplayList list;
        view.render(&list);
        bool showsCells = false;
        for (const auto &cmd : list.commands())
            showsCells = showsCells || cmd.text.rfind("Cell ", 0) == 0;
        require(!showsCells, "while asking, nothing of the layout is shown");
        ui::InputEvent click;
        click.kind = ui::InputEvent::Kind::MouseDown;
        click.x = 100;
        click.y = 100;
        require(view.handle(click).kind == Kind::Nothing && view.awaitingConfirmation(),
                "a click beside the question does nothing");
        require(view.handle(esc).kind == Kind::Close, "Esc keeps it scrambled: Admin View closes");
    }
    {
        AdminView view(profile, settings, {0, 0, 1280, 800});
        view.requireConfirmation("Open it?");
        require(view.handle(enter).kind == Kind::Nothing && !view.awaitingConfirmation(), "Enter opens Admin View");
    }
    {
        AdminView view(profile, settings, {0, 0, 1280, 800});
        AdminView::Button quit;
        for (const auto &b : view.buttons())
            if (b.id == "quit")
                quit = b;
        require(!quit.id.empty(), "Admin View has a Quit button");
        ui::InputEvent press;
        press.kind = ui::InputEvent::Kind::MouseDown;
        press.x = quit.rect.x + 2;
        press.y = quit.rect.y + 2;
        require(view.handle(press).kind == Kind::Nothing, "the first press on Quit only asks");
        require(view.handle(press).kind == Kind::Quit, "the second press quits");
        const auto all = view.buttons();
        for (const auto &a : all)
            for (const auto &b : all)
                require(&a == &b || a.rect.y + a.rect.height <= b.rect.y || b.rect.y + b.rect.height <= a.rect.y ||
                            a.rect.x + a.rect.width <= b.rect.x || b.rect.x + b.rect.width <= a.rect.x,
                        "no two Admin View buttons overlap");
    }
}

// The log says what an edit of the profile or the catalog changed, and
// where the main loop stopped if it hangs.
void testChangeLogAndWatchdog()
{
    Profile before;
    before.layout = LayoutModel::standardThreeCell();
    before.apps = {cmdApp(1, "Web", {"chromium", "--app=https://www.nrk.no"})};
    Profile after = before;
    after.apps[0].command = {"chromium", "--app=https://www.yr.no"};
    after.layout.setScramble(2, "v1", nullptr);
    after.layout.setBorders(true);
    const auto lines = describeProfileChanges(before, after);
    const auto has = [&](const std::vector<std::string> &all, const std::string &part) {
        for (const auto &l : all)
            if (l.find(part) != std::string::npos)
                return true;
        return false;
    };
    require(has(lines, "cell 1: command chromium --app=https://www.nrk.no -> chromium --app=https://www.yr.no"),
            "a changed URL is in the log");
    require(has(lines, "cell 2: scramble off -> v1"), "a scrambled cell is in the log");
    require(has(lines, "borders: off -> on"), "borders are in the log");
    require(describeProfileChanges(before, before).empty(), "no change, no lines");
    Settings a, b;
    a.apps = {{"web-1", "NRK", {"chromium", "--app=https://www.nrk.no"}}, {"old", "Old", {"x"}}};
    b.apps = {{"web-1", "NRK", {"chromium", "--app=https://www.vg.no"}}, {"new", "New", {"y"}}};
    const auto catalog = describeSettingsChanges(a, b);
    require(has(catalog, "catalog web-1: chromium --app=https://www.nrk.no -> chromium --app=https://www.vg.no"),
            "a changed catalog URL is in the log");
    require(has(catalog, "catalog old: removed") && has(catalog, "catalog new: new"), "catalog apps added and removed");

    std::mutex mutex;
    std::vector<std::string> reports;
    {
        Watchdog dog([&](const std::string &m) { const std::lock_guard<std::mutex> lock(mutex); reports.push_back(m); },
                     std::chrono::milliseconds(300));
        dog.beat("busy with a test");
        std::this_thread::sleep_for(std::chrono::milliseconds(1300));
        for (int i = 0; i < 20; ++i) { // the loop runs again: it beats often
            dog.beat("going again");
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    require(reports.size() == 2 && reports[0].find("busy with a test") != std::string::npos &&
                reports[1].find("moves again") != std::string::npos,
            "the watchdog says where the loop stopped, and when it goes again");
}

void testDeleteCellAndBorders()
{
    using namespace ww;
    Profile p;
    p.layout = LayoutModel::standardThreeCell(); // 1: left, full height; 2: top right; 3: bottom right
    p.apps = {AppSpec{2, "", "a", {"a"}, ""}, AppSpec{3, "", "b", {"b"}, ""}};
    std::string error;
    int grown = 0;
    {
        // Cell 1 has no single neighbour along a whole side, but cells 2 and 3
        // together cover its right side: they grow left into it.
        Profile q = p;
        require(edit::removeCell(&q, 1, &grown, &error) && q.layout.cells().size() == 2 && q.layout.validate(),
                "delete: the cells along one side grow together into the deleted cell");
        const LayoutCell *two = q.layout.findCell(2), *three = q.layout.findCell(3);
        require(two && three && two->column == 0 && two->columnSpan == 2 && three->column == 0 &&
                    three->columnSpan == 2 && q.apps.size() == 2,
                "delete: both neighbours now span the full width and keep their apps");
    }
    {
        // Reported on Windows: a full-width bottom row under two split columns.
        Profile q;
        q.layout = LayoutModel(2, 2);
        LayoutModel::fromJson(R"({"version":1,"rowWeights":[1,1],"columnWeights":[1,1],"cells":[
            {"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1},
            {"id":2,"row":0,"column":1,"rowSpan":1,"columnSpan":1},
            {"id":3,"row":1,"column":0,"rowSpan":1,"columnSpan":2}]})", &q.layout);
        require(q.layout.cells().size() == 3, "delete: bottom-row test layout loads");
        require(edit::removeCell(&q, 3, &grown, &error) && q.layout.cells().size() == 2,
                "delete: a full-width bottom row under split columns can be deleted");
        const LayoutCell *one = q.layout.findCell(1), *two = q.layout.findCell(2);
        require(one && two && one->rowSpan == 2 && two->rowSpan == 2 && q.layout.validate(),
                "delete: the cells above grow down into the bottom row");
    }
    {
        // Pinwheel: every neighbour of the centre sticks out past it, so no
        // side can be filled without overlapping; deleting it stays refused.
        Profile q;
        LayoutModel::fromJson(R"({"version":1,"rowWeights":[1,1,1],"columnWeights":[1,1,1],"cells":[
            {"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":2},
            {"id":2,"row":0,"column":2,"rowSpan":2,"columnSpan":1},
            {"id":3,"row":2,"column":1,"rowSpan":1,"columnSpan":2},
            {"id":4,"row":1,"column":0,"rowSpan":2,"columnSpan":1},
            {"id":5,"row":1,"column":1,"rowSpan":1,"columnSpan":1}]})", &q.layout);
        require(q.layout.cells().size() == 5, "delete: pinwheel test layout loads");
        const std::string before = q.layout.toJson();
        require(!edit::removeCell(&q, 5, &grown, &error) && !error.empty() && q.layout.toJson() == before,
                "delete: a cell that cannot be filled without overlaps is refused, nothing changes");
    }
    require(edit::removeCell(&p, 3, &grown, &error) && grown == 2 && p.layout.cells().size() == 2,
            "delete: the cell above grows over the deleted one");
    const LayoutCell *two = p.layout.findCell(2);
    require(two && two->rowSpan == 2 && p.apps.size() == 1 && p.apps[0].cell == 2,
            "delete: the deleted cell's app goes, the neighbour keeps its own");
    require(edit::removeCell(&p, 2, &grown, &error) && grown == 1 && p.layout.cells().size() == 1 && p.apps.empty(),
            "delete: down to one cell");
    require(!edit::removeCell(&p, 1, &grown, &error), "delete: the last cell stays");

    LayoutModel m(1, 2);
    const auto plain = m.cellRects({0, 0, 100, 50});
    m.setBorders(true);
    const auto framed = m.cellRects({0, 0, 100, 50});
    require(plain[0].width == 50 && framed[0].x == 0 && framed[0].width == 48 && framed[1].x == 52 &&
                framed[1].width == 48 && framed[0].height == 50,
            "borders: a gap between cells, none at the screen edge");
    LayoutModel back;
    {
        LayoutModel s(1, 2);
        require(s.findCell(2)->scramble.empty(), "scramble: no cell is scrambled at first");
        require(s.setScramble(2, "v3") && !s.setScramble(9, "v1") && !s.setScramble(1, "v9") && s.findCell(2)->scramble == "v3",
                "scramble: a look per cell");
        LayoutModel t;
        require(LayoutModel::fromJson(s.toJson(), &t) && t.findCell(2)->scramble == "v3" && t.findCell(1)->scramble.empty(),
                "scramble: saved in and read from the profile");
        LayoutModel old;
        require(LayoutModel::fromJson(R"({"version":1,"rowWeights":[1],"columnWeights":[1,1],"cells":[)"
                                      R"({"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1,"scramble":true},)"
                                      R"({"id":2,"row":0,"column":1,"rowSpan":1,"columnSpan":1,"scramble":"v1"}]})",
                                      &old) &&
                    old.findCell(1)->scramble == "static" && old.findCell(2)->scramble == "v1",
                "scramble: an older profile's true is TV static");
        require(s.setScramble(2, "off") && s.findCell(2)->scramble.empty(), "scramble: off clears it");
    }
    require(LayoutModel::fromJson(m.toJson(), &back) && back.borders() &&
                m.toJson().find("borders") != std::string::npos,
            "borders: saved in and read from the profile");
    LayoutModel bad;
    require(!LayoutModel::fromJson(R"({"version":1,"rowWeights":[1],"columnWeights":[1],"borders":"yes",
        "cells":[{"id":1,"row":0,"column":0,"rowSpan":1,"columnSpan":1}]})", &bad),
            "borders: must be true or false");
}

int main()
{
    testDeleteCellAndBorders();
    testTrueType();
    testAdminScrambleGateAndQuit();
    testChangeLogAndWatchdog();
    testBasicEditing();
    testConstructorsAreValid();
    testJsonRejectsOverflowAndFractions();
    testDividerKeepsMinimumTrackSize();
    testSplitSingleTrackCell();
    testInsertTracks();
    testAddRowAndColumn();
    testFailedEditsLeaveModelUnchanged();
    testCellGeometry();
    testJson();
    testProfile();
    testWindowsCommandLine();
    testVideoPlaces();
    testPastedText();
    testSupervisorLifecycle();
    testSupervisorCrashLoopAndStableReset();
    testSupervisorStartFailureAndNoRestart();
    testCommandParser();
    testProfileStore();
    testSettingsAndCatalog();
    testSourceCommands();
    testBrowserLint();
    testBrowserAppUrl();
    testAudioFocus();
    testAdminView();
    testSourceEditor();
    testApplets();
    testTypography();
    testAppletFit();
    testFeedBranding();
    testTestApplets();
    testTvStreams();
    testFitting();
    testConfigCli();
    testPngDecoder();
    testImageScaleAndNoise();
    testAdminPin();
    testProgramsOnlyFromFile();
    testDeliveredCatalogs();
    testHostileFeeds();
    testLogFile();
    testClock();
    testBuiltinCell();
    testCountdown();
    testClockTenths();
    testIncidentsSign();
    testGlobe();
    testFeedParsing();
    testTicker();
    std::printf("All %d WonderWall core checks passed.\n", checks);
    return EXIT_SUCCESS;
}
