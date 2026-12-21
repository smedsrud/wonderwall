#include "core/admin/profile_edit.h"

#include <algorithm>
#include <utility>

#include "core/json/json.h"

#include <algorithm>

namespace ww::edit {

namespace {
bool fail(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
    return false;
}

bool cellExists(const Profile &profile, int cell, std::string *error)
{
    if (profile.layout.findCell(cell))
        return true;
    return fail(error, "There is no cell " + std::to_string(cell) + ".");
}

// After a layout change: drop apps whose cell no longer exists.
void dropOrphanApps(Profile *profile)
{
    auto &apps = profile->apps;
    apps.erase(std::remove_if(apps.begin(), apps.end(),
                              [&](const AppSpec &a) { return !profile->layout.findCell(a.cell); }),
               apps.end());
}
}

bool split(Profile *profile, int cell, Orientation orientation, int *added, std::string *error)
{
    if (!cellExists(*profile, cell, error))
        return false;
    std::vector<int> before;
    for (const auto &c : profile->layout.cells())
        before.push_back(c.id);
    if (!profile->layout.splitCell(cell, orientation, error))
        return false;
    if (added) {
        *added = 0;
        for (const auto &c : profile->layout.cells()) {
            if (std::find(before.begin(), before.end(), c.id) == before.end())
                *added = c.id;
        }
    }
    return true;
}

int neighbour(const Profile &profile, int cell, int dx, int dy)
{
    const LayoutCell *sel = profile.layout.findCell(cell);
    if (!sel)
        return 0;
    for (const auto &other : profile.layout.cells()) {
        if (dx > 0 && other.column == sel->column + sel->columnSpan && other.row == sel->row &&
            other.rowSpan == sel->rowSpan)
            return other.id;
        if (dy > 0 && other.row == sel->row + sel->rowSpan && other.column == sel->column &&
            other.columnSpan == sel->columnSpan)
            return other.id;
        if (dx < 0 && other.column + other.columnSpan == sel->column && other.row == sel->row &&
            other.rowSpan == sel->rowSpan)
            return other.id;
        if (dy < 0 && other.row + other.rowSpan == sel->row && other.column == sel->column &&
            other.columnSpan == sel->columnSpan)
            return other.id;
    }
    return 0;
}

bool merge(Profile *profile, int cell, int other, int *kept, std::string *error)
{
    if (!cellExists(*profile, cell, error) || !cellExists(*profile, other, error))
        return false;
    const int keptId = std::min(cell, other);
    if (!profile->layout.mergeCells(cell, other, error))
        return false;
    auto &apps = profile->apps;
    const auto has = [&](int id) {
        return std::any_of(apps.begin(), apps.end(), [&](const AppSpec &a) { return a.cell == id; });
    };
    // The app of `cell` wins; if it has none, the other cell's app moves in.
    const int winner = has(cell) ? cell : other;
    const int loser = winner == cell ? other : cell;
    apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const AppSpec &a) { return a.cell == loser; }),
               apps.end());
    for (auto &a : apps) {
        if (a.cell == winner)
            a.cell = keptId;
    }
    dropOrphanApps(profile);
    if (kept)
        *kept = keptId;
    return true;
}

namespace {
// The cells that touch `cell` on one side (dx/dy as in neighbour()). They
// may replace it only if, together, they cover exactly that side and none
// sticks out beyond it.
bool growSideInto(Profile *profile, int cell, int *kept)
{
    const LayoutCell *found = profile->layout.findCell(cell);
    if (!found)
        return false;
    const LayoutCell sel = *found;
    for (const auto &[dx, dy] : {std::pair{-1, 0}, {0, -1}, {1, 0}, {0, 1}}) {
        const bool horizontal = dx != 0; // the side is vertical: neighbours left/right
        std::vector<LayoutCell> side;
        int covered = 0;
        bool fits = true;
        for (const auto &c : profile->layout.cells()) {
            const bool touches = dx < 0 ? c.column + c.columnSpan == sel.column
                               : dx > 0 ? c.column == sel.column + sel.columnSpan
                               : dy < 0 ? c.row + c.rowSpan == sel.row
                                        : c.row == sel.row + sel.rowSpan;
            if (!touches)
                continue;
            const int start = horizontal ? c.row : c.column;
            const int span = horizontal ? c.rowSpan : c.columnSpan;
            const int selStart = horizontal ? sel.row : sel.column;
            const int selSpan = horizontal ? sel.rowSpan : sel.columnSpan;
            const bool overlaps = start < selStart + selSpan && start + span > selStart;
            if (!overlaps)
                continue;
            if (start < selStart || start + span > selStart + selSpan) {
                fits = false; // sticks out: growing it would overlap other cells
                break;
            }
            side.push_back(c);
            covered += span;
        }
        if (!fits || side.empty() || covered != (horizontal ? sel.rowSpan : sel.columnSpan))
            continue;
        // Grow every cell on this side across the deleted cell.
        json::Value layout = profile->layout.toJsonValue();
        json::Value cells = json::Value::array();
        for (const auto &c : layout.find("cells")->asArray()) {
            int id = 0;
            json::readInt(c.find("id"), &id);
            if (id == cell)
                continue;
            const auto grows = std::find_if(side.begin(), side.end(), [&](const LayoutCell &s) { return s.id == id; });
            if (grows == side.end()) {
                cells.push(c);
                continue;
            }
            LayoutCell g = *grows;
            if (dx < 0) g.columnSpan += sel.columnSpan;
            if (dx > 0) { g.column = sel.column; g.columnSpan += sel.columnSpan; }
            if (dy < 0) g.rowSpan += sel.rowSpan;
            if (dy > 0) { g.row = sel.row; g.rowSpan += sel.rowSpan; }
            json::Value item;
            item.set("id", json::Value::number(g.id));
            item.set("row", json::Value::number(g.row));
            item.set("column", json::Value::number(g.column));
            item.set("rowSpan", json::Value::number(g.rowSpan));
            item.set("columnSpan", json::Value::number(g.columnSpan));
            cells.push(item);
        }
        layout.set("cells", cells);
        LayoutModel rebuilt;
        if (!LayoutModel::fromJsonValue(layout, &rebuilt)) // validates: no gaps, no overlaps
            continue;
        profile->layout = std::move(rebuilt);
        if (kept)
            *kept = side.front().id;
        return true;
    }
    return false;
}
}

bool removeCell(Profile *profile, int cell, int *grown, std::string *error)
{
    if (!cellExists(*profile, cell, error))
        return false;
    if (profile->layout.cells().size() < 2) {
        if (error)
            *error = "The last cell cannot be deleted.";
        return false;
    }
    int other = 0;
    for (const auto &[dx, dy] : {std::pair{-1, 0}, {0, -1}, {1, 0}, {0, 1}}) {
        other = neighbour(*profile, cell, dx, dy);
        if (other != 0)
            break;
    }
    if (!other) {
        // No single neighbour covers a whole side (e.g. a full-width bottom
        // row under split columns): let all the cells along one side grow
        // into the space together, if they exactly cover that side.
        Profile candidate = *profile;
        auto &apps = candidate.apps;
        apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const AppSpec &a) { return a.cell == cell; }),
                   apps.end());
        int kept = 0;
        if (growSideInto(&candidate, cell, &kept)) {
            *profile = std::move(candidate);
            if (grown)
                *grown = kept;
            return true;
        }
        if (error)
            *error = "Cell " + std::to_string(cell) +
                     " cannot be filled by the cells around it; merge or split them first.";
        return false;
    }
    Profile candidate = *profile;
    auto &apps = candidate.apps; // the deleted cell's app goes with it
    apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const AppSpec &a) { return a.cell == cell; }),
               apps.end());
    int kept = 0;
    if (!merge(&candidate, other, cell, &kept, error))
        return false;
    *profile = std::move(candidate);
    if (grown)
        *grown = kept;
    return true;
}

namespace {
bool addTrack(Profile *profile, int cell, bool column, std::vector<int> *added, std::string *error)
{
    if (!cellExists(*profile, cell, error))
        return false;
    const LayoutCell c = *profile->layout.findCell(cell);
    std::vector<int> ids;
    const bool ok = column ? profile->layout.addColumnAfter(c.column + c.columnSpan - 1, &ids, error)
                           : profile->layout.addRowAfter(c.row + c.rowSpan - 1, &ids, error);
    if (ok && added)
        *added = std::move(ids);
    return ok;
}
}

bool addRow(Profile *profile, int cell, std::vector<int> *added, std::string *error)
{
    return addTrack(profile, cell, false, added, error);
}

bool addColumn(Profile *profile, int cell, std::vector<int> *added, std::string *error)
{
    return addTrack(profile, cell, true, added, error);
}

bool setSizes(Profile *profile, bool rows, const std::vector<double> &weights, std::string *error)
{
    const int count = rows ? profile->layout.rows() : profile->layout.columns();
    if (static_cast<int>(weights.size()) != count)
        return fail(error, std::string("The grid has ") + std::to_string(count) + (rows ? " rows" : " columns") +
                               "; give exactly " + std::to_string(count) + " sizes.");
    return rows ? profile->layout.setRowWeights(weights, error) : profile->layout.setColumnWeights(weights, error);
}

bool setApp(Profile *profile, const Settings &settings, int cell, const std::string &appId, std::string *error)
{
    if (!cellExists(*profile, cell, error))
        return false;
    const CatalogApp *entry = appId.empty() ? nullptr : settings.find(appId);
    if (!appId.empty() && !entry)
        return fail(error, "There is no app '" + appId + "' in the catalog (settings.json).");
    auto &apps = profile->apps;
    apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const AppSpec &a) { return a.cell == cell; }),
               apps.end());
    if (entry) {
        AppSpec app;
        app.cell = cell;
        app.appId = appId;
        app.name = entry->name;
        apps.push_back(app);
        std::sort(apps.begin(), apps.end(), [](const AppSpec &a, const AppSpec &b) { return a.cell < b.cell; });
    }
    return true;
}

bool prepareSave(const Profile &profile, const Settings &settings, Profile *out, std::string *error)
{
    Profile toSave = profile;
    for (auto &app : toSave.apps) {
        if (!app.appId.empty())
            app.command.clear(); // the catalog owns the command
        app.problem.clear();
    }
    if (!toSave.validate(error))
        return false;
    Profile resolved = toSave;
    resolveApps(&resolved, settings);
    if (const auto warnings = lintProfile(resolved); !warnings.empty())
        return fail(error, warnings.front() + ". Choose a different app for one of them.");
    *out = std::move(toSave);
    return true;
}

} // namespace ww::edit
