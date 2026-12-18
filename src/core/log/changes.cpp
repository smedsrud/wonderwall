#include "core/log/changes.h"

#include <map>
#include <set>

namespace ww {

namespace {

std::string argv(const std::vector<std::string> &command)
{
    std::string out;
    for (const auto &arg : command) {
        if (!out.empty())
            out += ' ';
        out += arg.find(' ') == std::string::npos && !arg.empty() ? arg : '"' + arg + '"';
    }
    return out.empty() ? "(none)" : out;
}

std::string what(const AppSpec *app)
{
    if (!app)
        return "(no app)";
    if (!app->appId.empty())
        return "app " + app->appId;
    return "command " + argv(app->command);
}

std::string weights(const std::vector<double> &w)
{
    std::string out;
    for (double v : w)
        out += (out.empty() ? "" : " ") + std::to_string(v).substr(0, std::to_string(v).find('.') + 3);
    return out;
}

std::string place(const LayoutCell &c)
{
    return "row " + std::to_string(c.row) + " column " + std::to_string(c.column) + " size " +
           std::to_string(c.rowSpan) + "x" + std::to_string(c.columnSpan);
}

} // namespace

std::vector<std::string> describeProfileChanges(const Profile &before, const Profile &after)
{
    std::vector<std::string> out;
    const LayoutModel &a = before.layout, &b = after.layout;
    if (a.rows() != b.rows() || a.columns() != b.columns())
        out.push_back("grid: " + std::to_string(a.rows()) + "x" + std::to_string(a.columns()) + " -> " +
                      std::to_string(b.rows()) + "x" + std::to_string(b.columns()));
    else if (a.rowWeights() != b.rowWeights() || a.columnWeights() != b.columnWeights())
        out.push_back("grid sizes: rows " + weights(a.rowWeights()) + " / columns " + weights(a.columnWeights()) +
                      " -> rows " + weights(b.rowWeights()) + " / columns " + weights(b.columnWeights()));
    if (a.borders() != b.borders())
        out.push_back(std::string("borders: ") + (b.borders() ? "off -> on" : "on -> off"));
    if (before.restart != after.restart)
        out.push_back(std::string("restart crashed apps: ") + (after.restart ? "off -> on" : "on -> off"));
    std::map<int, const LayoutCell *> oldCells, newCells;
    for (const auto &c : a.cells())
        oldCells[c.id] = &c;
    for (const auto &c : b.cells())
        newCells[c.id] = &c;
    std::set<int> ids;
    for (const auto &[id, c] : oldCells)
        ids.insert(id);
    for (const auto &[id, c] : newCells)
        ids.insert(id);
    for (int id : ids) {
        const std::string cell = "cell " + std::to_string(id) + ": ";
        const auto o = oldCells.find(id), n = newCells.find(id);
        if (o == oldCells.end()) {
            out.push_back(cell + "new, " + place(*n->second) + ", " + what(after.appForCell(id)));
            continue;
        }
        if (n == newCells.end()) {
            out.push_back(cell + "removed (it had " + what(before.appForCell(id)) + ")");
            continue;
        }
        const LayoutCell &oc = *o->second, &nc = *n->second;
        if (oc.row != nc.row || oc.column != nc.column || oc.rowSpan != nc.rowSpan || oc.columnSpan != nc.columnSpan)
            out.push_back(cell + place(oc) + " -> " + place(nc));
        if (oc.scramble != nc.scramble)
            out.push_back(cell + "scramble " + (oc.scramble.empty() ? "off" : oc.scramble) + " -> " +
                          (nc.scramble.empty() ? "off" : nc.scramble));
        const AppSpec *oa = before.appForCell(id), *na = after.appForCell(id);
        if (oa && na && oa->appId.empty() && na->appId.empty()) {
            if (oa->command != na->command)
                out.push_back(cell + "command " + argv(oa->command) + " -> " + argv(na->command));
        } else if (const std::string ow = what(oa), nw = what(na); ow != nw) {
            out.push_back(cell + ow + " -> " + nw);
        }
    }
    return out;
}

std::vector<std::string> describeSettingsChanges(const Settings &before, const Settings &after)
{
    std::vector<std::string> out;
    if (before.allowCustomCommands != after.allowCustomCommands)
        out.push_back(std::string("catalog: own commands in the profile ") +
                      (after.allowCustomCommands ? "not allowed -> allowed" : "allowed -> not allowed"));
    if (before.allowCatalogEdit != after.allowCatalogEdit)
        out.push_back(std::string("catalog: editing in Admin View ") +
                      (after.allowCatalogEdit ? "not allowed -> allowed" : "allowed -> not allowed"));
    for (const auto &o : before.apps) {
        const CatalogApp *n = after.find(o.id);
        if (!n) {
            out.push_back("catalog " + o.id + ": removed (" + argv(o.command) + ")");
            continue;
        }
        if (o.name != n->name)
            out.push_back("catalog " + o.id + ": name \"" + o.name + "\" -> \"" + n->name + "\"");
        if (o.group != n->group)
            out.push_back("catalog " + o.id + ": group \"" + o.group + "\" -> \"" + n->group + "\"");
        if (o.command != n->command)
            out.push_back("catalog " + o.id + ": " + argv(o.command) + " -> " + argv(n->command));
    }
    for (const auto &n : after.apps)
        if (!before.find(n.id))
            out.push_back("catalog " + n.id + ": new, \"" + n.name + "\", " + argv(n.command));
    return out;
}

} // namespace ww
