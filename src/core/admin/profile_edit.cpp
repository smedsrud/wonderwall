#include "core/admin/profile_edit.h"

#include <algorithm>
#include <utility>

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
        if ((other = neighbour(*profile, cell, dx, dy)) != 0)
            break;
    }
    if (!other) {
        if (error)
            *error = "Cell " + std::to_string(cell) +
                     " has no neighbour that shares a whole side; merge or split the cells around it first.";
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
