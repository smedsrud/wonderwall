#include "core/admin/admin_view.h"

#include "core/admin/profile_edit.h"
#include "core/layout/fit.h"
#include "core/version.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace ww {

namespace {
constexpr int kMargin = 16;
constexpr int kGap = 8;
constexpr int kDividerTolerance = 6;
constexpr int kMinTrackPixels = 24;
constexpr int kSnapPixels = 8; // a dragged grid line this close to a snap point jumps to it

bool contains(const Rect &r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

std::string fit(const std::string &text, int width, const ui::FontMetrics &m)
{
    const int maxChars = std::max(0, width / std::max(1, m.charWidth));
    if (ui::textLength(text) <= maxChars)
        return text;
    // Cut on a code-point boundary and mark the cut.
    std::string out;
    int chars = 0;
    for (std::size_t i = 0; i < text.size() && chars < maxChars - 1; ++i) {
        out.push_back(text[i]);
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80)
            ++chars;
        while (i + 1 < text.size() && (static_cast<unsigned char>(text[i + 1]) & 0xC0) == 0x80)
            out.push_back(text[++i]);
    }
    return maxChars > 0 ? out + "~" : std::string();
}
}

AdminView::AdminView(Profile profile, Settings settings, Rect screen, ui::FontMetrics metrics)
    : working_(std::move(profile)), settings_(std::move(settings)), screen_(screen), metrics_(metrics)
{
    savedJson_ = working_.toJson();
    setScreen(screen);
    if (!working_.layout.cells().empty())
        selected_ = working_.layout.cells().front().id;
    if (const auto groups = settings_.groups(); !groups.empty())
        tab_ = groups.front();
    followApp();
}

void AdminView::setScreen(Rect screen)
{
    screen_ = screen;
    const int panelWidth = std::clamp(screen.width / 4, 300, 440);
    const int barHeight = metrics_.lineHeight * 2 + kGap * 2;
    panel_ = {screen.x + screen.width - panelWidth, screen.y, panelWidth, screen.height - barHeight};
    bar_ = {screen.x, screen.y + screen.height - barHeight, screen.width, barHeight};
    // The preview keeps the screen's aspect ratio, so it shows the real layout.
    const int availW = screen.width - panelWidth - 2 * kMargin;
    const int availH = screen.height - barHeight - 2 * kMargin;
    int w = availW, h = screen.height > 0 ? availW * screen.height / std::max(1, screen.width) : availH;
    if (h > availH) {
        h = availH;
        w = availH * screen.width / std::max(1, screen.height);
    }
    preview_ = {screen.x + kMargin + (availW - w) / 2, screen.y + kMargin + (availH - h) / 2, w, h};
}

void AdminView::offerLayout(const LayoutModel &layout, std::string why)
{
    const auto &have = working_.layout;
    if (layout.rows() != have.rows() || layout.columns() != have.columns() || layout.cells().size() != have.cells().size())
        return;
    for (std::size_t i = 0; i < layout.cells().size(); ++i) {
        const LayoutCell &a = layout.cells()[i], &b = have.cells()[i];
        if (a.id != b.id || a.row != b.row || a.column != b.column || a.rowSpan != b.rowSpan || a.columnSpan != b.columnSpan)
            return;
    }
    if (!working_.layout.setRowWeights(layout.rowWeights()) || !working_.layout.setColumnWeights(layout.columnWeights()))
        return;
    message_ = std::move(why);
}

bool AdminView::dirty() const
{
    return working_.toJson() != savedJson_;
}

Rect AdminView::previewCellRect(int cellId) const
{
    return working_.layout.cellRect(cellId, preview_);
}

int AdminView::cellAt(int x, int y) const
{
    const auto rects = working_.layout.cellRects(preview_);
    const auto &cells = working_.layout.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (contains(rects[i], x, y))
            return cells[i].id;
    }
    return 0;
}

const LayoutCell *AdminView::neighbour(int dx, int dy) const
{
    return working_.layout.findCell(edit::neighbour(working_, selected_, dx, dy));
}

std::vector<AdminView::Button> AdminView::buttons() const
{
    if (!gate_.empty()) {
        const int w = std::min(screen_.width - 40, 520), h = metrics_.lineHeight + 16;
        const int x = screen_.x + (screen_.width - w) / 2, y = screen_.y + screen_.height / 2 + metrics_.lineHeight;
        const int half = (w - 12) / 2;
        return {{"gate-open", "Open Admin View", {x, y, half, h}, true},
                {"gate-back", "Keep scrambled", {x + half + 12, y, half, h}, true, true}};
    }
    std::vector<Button> list;
    const int x = panel_.x + kMargin;
    const int fullW = panel_.width - 2 * kMargin;
    const int halfW = (fullW - kGap) / 2;
    const int h = metrics_.lineHeight + 12;
    int y = panel_.y + kMargin + metrics_.lineHeight * 3 + kGap; // below title and cell header
    const LayoutCell *sel = working_.layout.findCell(selected_);
    const bool have = sel != nullptr;
    const bool canGrowColumns = working_.layout.columns() < LayoutModel::maxTracks();
    const bool canGrowRows = working_.layout.rows() < LayoutModel::maxTracks();

    const auto pair = [&](Button a, Button b) {
        a.rect = {x, y, halfW, h};
        b.rect = {x + halfW + kGap, y, halfW, h};
        list.push_back(std::move(a));
        list.push_back(std::move(b));
        y += h + kGap;
    };
    pair({"split-h", "Split |", {}, have && (sel->columnSpan > 1 || canGrowColumns)},
         {"split-v", "Split -", {}, have && (sel->rowSpan > 1 || canGrowRows)});
    pair({"merge-right", "Merge right", {}, neighbour(1, 0) != nullptr},
         {"merge-down", "Merge down", {}, neighbour(0, 1) != nullptr});
    pair({"insert-column", "+ Column", {}, have && canGrowColumns},
         {"insert-row", "+ Row", {}, have && canGrowRows});
    const bool borders = working_.layout.borders();
    pair({"delete-cell", "Delete cell", {}, have && working_.layout.cells().size() > 1},
         {"borders", borders ? "[x] Borders" : "[ ] Borders", {}, true, borders});
    {
        const std::string look = have ? sel->scramble : std::string();
        list.push_back({"scramble", "Scramble this cell: " + (look.empty() ? std::string("off") : look), {x, y, fullW, h}, have,
                        !look.empty()});
        y += h + kGap;
    }
    {
        // The cell gets a video's shape. Lit when it has it already.
        bool fits = false, possible = false;
        if (have) {
            fits = std::abs(fitting::mismatch(working_.layout.cellRect(selected_, screen_), fitting::kVideo)) < 0.005;
            LayoutModel trial = working_.layout;
            possible = !fits && fitting::fitCell(&trial, selected_, screen_, fitting::kVideo);
        }
        list.push_back({"fit-video", fits ? "Cell is 16:9" : "Fit cell to 16:9 video", {x, y, fullW, h}, fits || possible, fits});
        y += h + kGap;
    }

    y += metrics_.lineHeight + kGap; // "Application" heading
    const AppSpec *current = have ? working_.appForCell(selected_) : nullptr;
    // One tab per catalog group (none when there is only one), in rows that
    // wrap; the list below shows the apps of the chosen tab.
    const auto groups = settings_.groups();
    if (groups.size() > 1) {
        int tx = x;
        for (const auto &group : groups) {
            const std::string label = group.empty() ? "Other" : group;
            const int w = std::min(fullW, ui::textLength(label) * metrics_.charWidth + 20);
            if (tx > x && tx + w > x + fullW) {
                tx = x;
                y += h + 4;
            }
            list.push_back({"tab:" + group, label, {tx, y, w, h}, true, group == tab_});
            tx += w + 4;
        }
        y += h + kGap;
    }
    // The apps of the open tab, in the space between the tabs and Start /
    // Stop. When they do not all fit, the list scrolls a row at a time
    // (mouse wheel or trackpad over it) and a bar at its right shows where.
    struct Entry
    {
        std::string id, label;
        bool active;
    };
    std::vector<Entry> entries{{"app:", "(none)", have && !current}};
    for (const auto &app : settings_.apps)
        if (groups.size() <= 1 || app.group == tab_)
            entries.push_back({"app:" + app.id, app.name.empty() ? app.id : app.name, current && current->appId == app.id});
    if (current && current->appId.empty())
        entries.push_back({"app-custom", "custom: " + (current->command.empty() ? std::string("?") : current->command.front()),
                           true});
    const int bottom = panel_.y + panel_.height - kMargin - h;
    const int quitY = bottom - h - metrics_.lineHeight - 12;
    const int rowH = h + 4;
    const int total = static_cast<int>(entries.size());
    const int visible = std::clamp((quitY - kGap - h - kGap - y + 4) / rowH, 1, std::max(1, total));
    const int first = std::clamp(appScroll_, 0, std::max(0, total - visible));
    const int listW = total > visible ? fullW - 10 : fullW;
    list_ = {{x, y, fullW, visible * rowH - 4}, first, visible, total};
    for (int i = first; i < first + visible && i < total; ++i)
        list.push_back({entries[i].id, entries[i].label, {x, y + (i - first) * rowH, listW, h}, have, entries[i].active});
    y = std::max(quitY - kGap - h, y + visible * rowH - 4 + kGap);
    pair({"start", "Start", {}, have && current != nullptr},
         {"stop", "Stop", {}, have && current != nullptr});

    // Save / Discard / Close sit at the bottom of the panel; Quit above them,
    // with the version line in between.
    list.push_back({"quit", confirmQuit_ ? "Really quit WonderWall?" : "Quit WonderWall",
                    {x, quitY, fullW, h}, true, confirmQuit_});

    const int thirdW = (fullW - 2 * kGap) / 3;
    list.push_back({"save", "Save", {x, bottom, thirdW, h}, dirty(), dirty()});
    list.push_back({"discard", "Discard", {x + thirdW + kGap, bottom, thirdW, h}, dirty()});
    list.push_back({"close", "Close", {x + 2 * (thirdW + kGap), bottom, thirdW, h}, true});
    return list;
}

void AdminView::select(int cellId)
{
    if (working_.layout.findCell(cellId)) {
        selected_ = cellId;
        confirmClose_ = false;
        followApp();
    }
}

void AdminView::followApp()
{
    const auto groups = settings_.groups();
    const AppSpec *app = working_.appForCell(selected_);
    const CatalogApp *entry = app && !app->appId.empty() ? settings_.find(app->appId) : nullptr;
    if (entry)
        tab_ = entry->group;
    else if (std::find(groups.begin(), groups.end(), tab_) == groups.end())
        tab_ = groups.empty() ? std::string() : groups.front();
    showCurrentApp();
}

void AdminView::showCurrentApp()
{
    appScroll_ = 0;
    const std::string id = [&] {
        const AppSpec *app = working_.appForCell(selected_);
        return app ? (app->appId.empty() ? std::string("app-custom") : "app:" + app->appId) : std::string("app:");
    }();
    for (int pass = 0; pass < 2; ++pass) { // lay out, then scroll to the row of the cell's app
        bool shown = false;
        for (const auto &button : buttons())
            shown = shown || button.id == id;
        if (shown)
            return;
        int row = 0, found = -1; // its row: "(none)" first, then the tab's apps in catalog order
        const auto groups = settings_.groups();
        for (const auto &app : settings_.apps)
            if (groups.size() <= 1 || app.group == tab_) {
                ++row;
                if ("app:" + app.id == id)
                    found = row;
            }
        if (id == "app-custom")
            found = row + 1; // last
        if (found < 0)
            return; // not in this tab: its top
        appScroll_ = std::max(0, found - list_.visible + 1);
    }
}



void AdminView::moveSelection(int dx, int dy)
{
    const Rect r = previewCellRect(selected_);
    // A point just outside the selected cell, in the middle of that side.
    const int x = dx < 0 ? r.x - 2 : dx > 0 ? r.x + r.width + 1 : r.x + r.width / 2;
    const int y = dy < 0 ? r.y - 2 : dy > 0 ? r.y + r.height + 1 : r.y + r.height / 2;
    if (const int id = cellAt(x, y))
        select(id);
}

AdminView::Cursor AdminView::cursorAt(int x, int y) const
{
    Drag drag;
    if (drag_.active)
        drag = drag_;
    else if (!hitDivider(x, y, &drag))
        return Cursor::Arrow;
    return drag.columns ? Cursor::ResizeColumns : Cursor::ResizeRows;
}

bool AdminView::hitDivider(int x, int y, Drag *drag) const
{
    if (!contains(preview_, x, y))
        return false;
    const auto xs = working_.layout.columnEdges(preview_);
    for (std::size_t i = 1; i + 1 < xs.size(); ++i) {
        if (std::abs(x - xs[i]) > kDividerTolerance)
            continue;
        // Only where the line is visible: the cell left of it must end there.
        const int left = cellAt(xs[i] - 1, y);
        const LayoutCell *cell = working_.layout.findCell(left);
        if (cell && cell->column + cell->columnSpan == static_cast<int>(i)) {
            *drag = {true, true, static_cast<int>(i), -1, {}};
            return true;
        }
    }
    const auto ys = working_.layout.rowEdges(preview_);
    for (std::size_t i = 1; i + 1 < ys.size(); ++i) {
        if (std::abs(y - ys[i]) > kDividerTolerance)
            continue;
        const int above = cellAt(x, ys[i] - 1);
        const LayoutCell *cell = working_.layout.findCell(above);
        if (cell && cell->row + cell->rowSpan == static_cast<int>(i)) {
            *drag = {true, false, static_cast<int>(i), -1, {}};
            return true;
        }
    }
    return false;
}

void AdminView::dragTo(int x, int y, bool free)
{
    const auto edges = drag_.columns ? working_.layout.columnEdges(preview_)
                                     : working_.layout.rowEdges(preview_);
    const auto i = static_cast<std::size_t>(drag_.edge);
    if (drag_.edge < 1 || i + 1 >= edges.size()) {
        drag_.active = false; // the line no longer exists (layout changed mid-drag)
        return;
    }
    const int lo = edges[i - 1] + kMinTrackPixels;
    const int hi = edges[i + 1] - kMinTrackPixels;
    if (lo >= hi)
        return;
    int pos = std::clamp(drag_.columns ? x : y, lo, hi);
    drag_.snapped = -1;
    drag_.why.clear();
    if (!free) {
        // Snap points near the pointer: simple parts of the screen, and where
        // a cell beside the line would be 16:9 (the line moves only that one
        // edge of it, so its other side stays put).
        struct Target
        {
            double at;
            std::string why;
        };
        std::vector<Target> targets;
        const double from = edges.front(), length = edges.back() - edges.front();
        for (const auto &[n, d] : {std::pair{1, 2}, {1, 3}, {2, 3}, {1, 4}, {3, 4}})
            targets.push_back({from + length * n / d, std::to_string(n) + "/" + std::to_string(d)});
        const auto rects = working_.layout.cellRects(preview_);
        const auto &cells = working_.layout.cells();
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const LayoutCell &cell = cells[c];
            const Rect &r = rects[c];
            const int start = drag_.columns ? cell.column : cell.row;
            const int end = start + (drag_.columns ? cell.columnSpan : cell.rowSpan);
            const double size = drag_.columns ? r.width : r.height;
            const double want = drag_.columns ? r.height * fitting::kVideo : r.width / fitting::kVideo;
            const std::string why = "Cell " + std::to_string(cell.id) + " 16:9";
            if (end == drag_.edge)
                targets.push_back({edges[i] + want - size, why}); // the cell before the line
            else if (start == drag_.edge)
                targets.push_back({edges[i] - (want - size), why}); // the cell after it
        }
        double best = kSnapPixels + 1;
        for (const auto &target : targets) {
            const int at = static_cast<int>(std::lround(target.at));
            const int raw = drag_.columns ? x : y;
            if (at < lo || at > hi || std::abs(at - raw) >= best)
                continue;
            best = std::abs(at - raw);
            pos = at;
            drag_.snapped = at;
            drag_.why = target.why;
        }
    }
    const double first = pos - edges[i - 1];
    const double second = edges[i + 1] - pos;
    if (drag_.columns)
        working_.layout.resizeColumnDivider(drag_.edge - 1, first, second);
    else
        working_.layout.resizeRowDivider(drag_.edge - 1, first, second);
}

void AdminView::layoutChanged(const std::string &what)
{
    message_ = what;
    confirmClose_ = false;
    drag_.active = false; // a drag never survives a layout change
}

void AdminView::requireConfirmation(std::string question)
{
    gate_ = std::move(question);
}

AdminView::Action AdminView::press(const Button &button)
{
    Action action;
    if (!button.enabled)
        return action;
    if (button.id == "gate-open") {
        gate_.clear();
        message_ = "Scramble is off while Admin View is open; it comes back when you close it.";
        return action;
    }
    if (button.id == "gate-back") {
        action.kind = Action::Kind::Close;
        return action;
    }
    if (button.id == "quit") {
        if (confirmQuit_) {
            action.kind = Action::Kind::Quit;
            message_ = "Quitting...";
        } else {
            confirmQuit_ = true;
            message_ = "Quit stops WonderWall and every app in its cells. Press it again to quit.";
        }
        return action;
    }
    confirmQuit_ = false; // any other button: no longer about to quit
    std::string error;
    const int sel = selected_;
    if (button.id == "split-h" || button.id == "split-v") {
        if (edit::split(&working_, sel, button.id == "split-h" ? Orientation::Horizontal : Orientation::Vertical,
                        nullptr, &error))
            layoutChanged("Cell " + std::to_string(sel) + " split.");
        else
            message_ = error;
    } else if (button.id == "fit-video") {
        if (button.active)
            message_ = "Cell " + std::to_string(sel) + " is 16:9 already.";
        else if (fitting::fitCell(&working_.layout, sel, screen_, fitting::kVideo))
            layoutChanged("Cell " + std::to_string(sel) + " is 16:9 now: a video fills it with no bars.");
        else
            message_ = "Cell " + std::to_string(sel) + " cannot be 16:9: the cells around it would get too small.";
    } else if (button.id == "merge-right" || button.id == "merge-down") {
        const int other = edit::neighbour(working_, sel, button.id == "merge-right" ? 1 : 0,
                                          button.id == "merge-down" ? 1 : 0);
        int kept = 0;
        if (other && edit::merge(&working_, sel, other, &kept, &error)) {
            selected_ = kept;
            layoutChanged("Cells merged.");
        } else if (other) {
            message_ = error;
        }
    } else if (button.id == "delete-cell") {
        int grown = 0;
        if (edit::removeCell(&working_, sel, &grown, &error)) {
            selected_ = grown;
            layoutChanged("Cell " + std::to_string(sel) + " deleted; cell " + std::to_string(grown) + " took its place.");
        } else {
            message_ = error;
        }
    } else if (button.id == "scramble") {
        // off -> static -> v1 .. v4 -> off; Save shows it on the wall.
        static const char *const looks[] = {"", "static", "v1", "v2", "v3", "v4"};
        const LayoutCell *cell = working_.layout.findCell(sel);
        std::size_t next = 0;
        for (std::size_t i = 0; cell && i < std::size(looks); ++i)
            if (cell->scramble == looks[i])
                next = (i + 1) % std::size(looks);
        working_.layout.setScramble(sel, looks[next], &error);
        layoutChanged(next == 0 ? "Cell " + std::to_string(sel) + " is not scrambled."
                                : "Cell " + std::to_string(sel) + " is scrambled with " + looks[next] + " (Save to show it).");
    } else if (button.id == "borders") {
        working_.layout.setBorders(!working_.layout.borders());
        layoutChanged(working_.layout.borders() ? "Borders between the cells: on." : "Borders between the cells: off.");
    } else if (button.id == "insert-column" || button.id == "insert-row") {
        const LayoutCell cell = *working_.layout.findCell(sel);
        const bool column = button.id == "insert-column";
        std::vector<int> added;
        const bool ok = column ? edit::addColumn(&working_, sel, &added, &error)
                               : edit::addRow(&working_, sel, &added, &error);
        if (ok) {
            // Select the new cell right beside (or below) the selected one.
            for (int id : added) {
                const LayoutCell *fresh = working_.layout.findCell(id);
                if (fresh && (column ? fresh->row == cell.row : fresh->column == cell.column)) {
                    selected_ = id;
                    break;
                }
            }
            std::string list;
            for (int id : added)
                list += (list.empty() ? "" : ", ") + std::to_string(id);
            layoutChanged(std::string(column ? "Column added right of" : "Row added below") + " cell " +
                          std::to_string(sel) + ": new " + (added.size() == 1 ? "cell " : "cells ") + list +
                          ".");
        } else {
            message_ = error;
        }
    } else if (button.id.rfind("tab:", 0) == 0) {
        tab_ = button.id.substr(4);
        appScroll_ = 0;
    } else if (button.id.rfind("app:", 0) == 0) {
        const std::string appId = button.id.substr(4);
        if (edit::setApp(&working_, settings_, sel, appId, &error))
            layoutChanged(appId.empty() ? "Cell " + std::to_string(sel) + " has no app."
                                        : "Cell " + std::to_string(sel) + " will run " + button.label + ".");
        else
            message_ = error;
    } else if (button.id == "start" || button.id == "stop") {
        action.kind = button.id == "start" ? Action::Kind::StartCell : Action::Kind::StopCell;
        action.cell = sel;
        message_ = (button.id == "start" ? "Starting cell " : "Stopping cell ") + std::to_string(sel) + ".";
    } else if (button.id == "save") {
        Profile toSave;
        if (!edit::prepareSave(working_, settings_, &toSave, &error)) {
            message_ = "Cannot save: " + error;
            return action;
        }
        action.kind = Action::Kind::Save;
        action.profile = std::move(toSave);
        message_ = "Saving...";
    } else if (button.id == "discard") {
        Profile saved;
        if (Profile::fromJson(savedJson_, &saved, &error)) {
            working_ = std::move(saved);
            if (!working_.layout.findCell(selected_) && !working_.layout.cells().empty())
                selected_ = working_.layout.cells().front().id;
            layoutChanged("Changes discarded.");
        }
    } else if (button.id == "close") {
        if (dirty() && !confirmClose_) {
            confirmClose_ = true;
            message_ = "Unsaved changes. Close again to discard them, or Save.";
            return action;
        }
        action.kind = Action::Kind::Close;
    }
    return action;
}

AdminView::Action AdminView::handle(const ui::InputEvent &event)
{
    using Kind = ui::InputEvent::Kind;
    if (!gate_.empty()) { // only the question: open, or keep scrambled
        if (event.kind == Kind::MouseDown) {
            for (const auto &button : buttons())
                if (contains(button.rect, event.x, event.y))
                    return press(button);
        } else if (event.kind == Kind::KeyDown) {
            if (event.key == ui::Key::Enter)
                return press(buttons().front());
            if (event.key == ui::Key::Escape || event.key == ui::Key::F10)
                return press(buttons().back());
        }
        return {};
    }
    switch (event.kind) {
    case Kind::MouseDown: {
        drag_.active = false; // a new press always ends an unfinished drag
        for (const auto &button : buttons()) {
            if (contains(button.rect, event.x, event.y))
                return press(button);
        }
        Drag drag;
        if (hitDivider(event.x, event.y, &drag)) {
            drag_ = drag;
            return {};
        }
        if (const int id = cellAt(event.x, event.y))
            select(id);
        return {};
    }
    case Kind::Scroll:
        buttons(); // where the app list is now
        if (contains(list_.area, event.x, event.y))
            appScroll_ = std::clamp(list_.first + event.rows, 0, std::max(0, list_.total - list_.visible));
        return {};
    case Kind::MouseMove:
        if (drag_.active)
            dragTo(event.x, event.y, event.shift);
        return {};
    case Kind::MouseUp:
        if (drag_.active) {
            dragTo(event.x, event.y, event.shift);
            drag_.active = false;
            layoutChanged(drag_.why.empty() ? "Size changed." : "Size changed: snapped to " + drag_.why + ".");
        }
        return {};
    case Kind::KeyDown:
        switch (event.key) {
        case ui::Key::Left: moveSelection(-1, 0); break;
        case ui::Key::Right: moveSelection(1, 0); break;
        case ui::Key::Up: moveSelection(0, -1); break;
        case ui::Key::Down: moveSelection(0, 1); break;
        case ui::Key::Escape:
        case ui::Key::F10:
            for (const auto &button : buttons()) {
                if (button.id == "close")
                    return press(button);
            }
            break;
        default: break;
        }
        return {};
    }
    return {};
}

void AdminView::onSaved(bool ok, const std::string &error)
{
    if (ok) {
        savedJson_ = working_.toJson();
        message_ = "Saved. Cells restart with the new layout.";
    } else {
        message_ = "Save failed: " + error;
    }
    confirmClose_ = false;
}

void AdminView::render(ui::DisplayList *out, const StatusText &status) const
{
    if (!gate_.empty()) { // only the question: nothing of the layout or the apps is shown
        namespace c = ui::colors;
        out->fill(screen_, c::background);
        const ui::FontMetrics &gm = metrics_;
        const auto buttonsNow = buttons();
        const Rect &first = buttonsNow.front().rect;
        const int bx = first.x, bw = buttonsNow.back().rect.x + buttonsNow.back().rect.width - first.x;
        const Rect box{bx - 20, first.y - 3 * gm.lineHeight - 36, bw + 40, 4 * gm.lineHeight + 64};
        out->fill(box, c::panel);
        out->frame(box, c::selection, 2);
        out->text(bx, box.y + 16, c::text, fit("WonderWall is scrambled", bw, gm));
        out->text(bx, box.y + 16 + gm.lineHeight + 6, c::textDim, fit(gate_, bw, gm));
        for (const auto &button : buttonsNow) {
            out->fill(button.rect, button.active ? c::buttonActive : c::button);
            out->text(button.rect.x + 8, button.rect.y + (button.rect.height - gm.lineHeight) / 2, c::text,
                      fit(button.label, button.rect.width - 16, gm));
        }
        return;
    }
    namespace c = ui::colors;
    const auto &m = metrics_;
    out->fill(screen_, c::background);

    // Layout preview.
    const auto rects = working_.layout.cellRects(preview_);
    const auto &cells = working_.layout.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const Rect r = rects[i];
        const LayoutCell &cell = cells[i];
        const AppSpec *app = working_.appForCell(cell.id);
        std::string state = status ? status(cell.id) : std::string();
        state = state.substr(0, state.find(':')); // the detail is shown in the panel
        if (state == "empty")
            state.clear(); // "(no app)" already says it
        out->fill(r, app ? c::cell : c::cellEmpty);
        const ui::Color edge = state == "running" ? c::running
                               : (state == "failed" || state == "waiting") ? c::problem
                                                                            : c::divider;
        out->frame(r, edge, 1);
        const int tx = r.x + kGap, tw = r.width - 2 * kGap;
        int ty = r.y + kGap;
        if (r.height >= m.lineHeight + kGap) {
            out->text(tx, ty, c::text, fit("Cell " + std::to_string(cell.id), tw, m));
            ty += m.lineHeight;
        }
        if (r.height >= 2 * m.lineHeight + kGap) {
            std::string name = "(no app)";
            const CatalogApp *entry = app && !app->appId.empty() ? settings_.find(app->appId) : nullptr;
            if (entry && !entry->name.empty())
                name = entry->name;
            else if (app)
                name = !app->name.empty() ? app->name : !app->appId.empty() ? app->appId
                                                         : app->command.empty() ? "?" : app->command.front();
            out->text(tx, ty, app ? c::text : c::textDim, fit(name, tw, m));
            ty += m.lineHeight;
        }
        if (!state.empty() && r.height >= 3 * m.lineHeight + kGap)
            out->text(tx, ty, edge == c::divider ? c::textDim : edge, fit(state, tw, m));
    }
    if (const LayoutCell *sel = working_.layout.findCell(selected_)) {
        (void)sel;
        out->frame(previewCellRect(selected_), c::selection, 3);
    }
    // A dragged grid line that snapped: a guide across the preview, and why.
    if (drag_.active && drag_.snapped >= 0) {
        const Rect line = drag_.columns ? Rect{drag_.snapped - 1, preview_.y, 3, preview_.height}
                                        : Rect{preview_.x, drag_.snapped - 1, preview_.width, 3};
        out->fill(line, c::guide);
        const int w = (ui::textLength(drag_.why) + 2) * m.charWidth;
        const Rect tag = drag_.columns ? Rect{std::min(drag_.snapped + 6, preview_.x + preview_.width - w), preview_.y + 6, w,
                                              m.lineHeight + 4}
                                       : Rect{preview_.x + 6, std::max(preview_.y, drag_.snapped - m.lineHeight - 10), w,
                                              m.lineHeight + 4};
        out->fill(tag, c::panel);
        out->frame(tag, c::guide, 1);
        out->text(tag.x + m.charWidth, tag.y + 2, c::guide, drag_.why);
    }

    // Side panel.
    out->fill(panel_, c::panel);
    const int px = panel_.x + kMargin, pw = panel_.width - 2 * kMargin;
    out->text(px, panel_.y + kMargin, c::text, fit("WonderWall - Admin View", pw, m));
    out->text(px, panel_.y + kMargin + m.lineHeight + 4, c::textDim,
              fit("Cell " + std::to_string(selected_) + (dirty() ? "   * unsaved changes" : ""), pw, m));
    // State of the selected cell, with the reason if it is not running.
    const std::string selectedState = status ? status(selected_) : std::string();
    if (!selectedState.empty() && selectedState != "empty") {
        const std::string word = selectedState.substr(0, selectedState.find(':'));
        const ui::Color color = word == "running" ? c::running
                                : (word == "failed" || word == "waiting") ? c::problem
                                                                         : c::textDim;
        out->text(px, panel_.y + kMargin + 2 * (m.lineHeight + 4), color, fit(selectedState, pw, m));
    }
    // Which build this is, just above Save / Discard / Close.
    out->text(px, panel_.y + panel_.height - kMargin - (m.lineHeight + 12) - m.lineHeight - 6, c::textDim,
              fit("Version " + version(), pw, m));
    bool headingDone = false;
    for (const auto &button : buttons()) {
        if (!headingDone && (button.id.rfind("app", 0) == 0 || button.id.rfind("tab:", 0) == 0)) {
            out->text(px, button.rect.y - m.lineHeight - 4, c::textDim, "Application");
            headingDone = true;
        }
        const ui::Color bg = !button.enabled ? c::buttonDisabled : button.active ? c::buttonActive : c::button;
        out->fill(button.rect, bg);
        const int textX = button.rect.x + 8;
        const int textY = button.rect.y + (button.rect.height - m.lineHeight) / 2;
        out->text(textX, textY, button.enabled ? c::text : c::textDim,
                  fit(button.label, button.rect.width - 16, m));
    }

    // The app list's scroll bar, when it does not all fit.
    if (list_.total > list_.visible) {
        const Rect &a = list_.area;
        const Rect track{a.x + a.width - 6, a.y, 6, a.height};
        out->fill(track, c::buttonDisabled);
        const int thumbH = std::max(16, a.height * list_.visible / list_.total);
        const int thumbY = a.y + (a.height - thumbH) * list_.first / std::max(1, list_.total - list_.visible);
        out->fill({track.x, thumbY, track.width, thumbH}, c::divider);
    }

    // Message bar.

    out->fill(bar_, c::panel);
    const int bx = bar_.x + kMargin, bw = bar_.width - 2 * kMargin;
    out->text(bx, bar_.y + kGap, c::text, fit(message_, bw, m));
    out->text(bx, bar_.y + kGap + m.lineHeight, c::textDim,
              fit("Click a cell to select it. Drag grid lines to resize (they snap; Shift: freely). Arrows move. Esc or F10 closes.", bw, m));
}

} // namespace ww
