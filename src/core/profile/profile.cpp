#include "core/profile/profile.h"

#include "core/json/json.h"

#include <set>

namespace ww {

namespace {
constexpr std::size_t kMaxArgs = 64;
constexpr std::size_t kMaxCommandBytes = 32000; // below Windows' 32767-char limit
constexpr std::size_t kMaxNameBytes = 200;

bool fail(std::string *error, const std::string &message)
{
    if (error)
        *error = message;
    return false;
}
}

const AppSpec *Profile::appForCell(int cellId) const noexcept
{
    for (const auto &app : apps) {
        if (app.cell == cellId)
            return &app;
    }
    return nullptr;
}

bool Profile::validate(std::string *error) const
{
    if (!layout.validate(error))
        return false;
    std::set<int> used;
    for (const auto &app : apps) {
        const std::string where = "App for cell " + std::to_string(app.cell);
        if (!layout.findCell(app.cell))
            return fail(error, where + " refers to a cell that does not exist.");
        if (!used.insert(app.cell).second)
            return fail(error, where + " is defined more than once.");
        if (app.name.size() > kMaxNameBytes)
            return fail(error, where + " has a name that is too long.");
        if (!app.appId.empty()) {
            if (app.appId.size() > 64 ||
                app.appId.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") != std::string::npos)
                return fail(error, where + " has an invalid app id.");
            continue; // the command comes from the catalog
        }
        if (app.command.empty() || app.command.front().empty())
            return fail(error, where + " has no program to run.");
        if (app.command.size() > kMaxArgs)
            return fail(error, where + " has too many arguments.");
        std::size_t bytes = 0;
        for (const auto &arg : app.command) {
            bytes += arg.size() + 3;
            if (arg.find('\0') != std::string::npos)
                return fail(error, where + " has an argument with a NUL character.");
        }
        if (bytes > kMaxCommandBytes)
            return fail(error, where + " has a command line that is too long.");
    }
    return true;
}

std::string Profile::toJson() const
{
    json::Value root;
    root.set("version", json::Value::number(1));
    root.set("restart", json::Value::boolean(restart));
    if (textSize > 0)
        root.set("textSize", json::Value::number(textSize));
    root.set("layout", layout.toJsonValue());
    json::Value list = json::Value::array();
    for (const auto &app : apps) {
        json::Value item;
        item.set("cell", json::Value::number(app.cell));
        if (!app.name.empty())
            item.set("name", json::Value::string(app.name));
        if (!app.appId.empty()) {
            item.set("app", json::Value::string(app.appId)); // command lives in the catalog
        } else {
            json::Value command = json::Value::array();
            for (const auto &arg : app.command)
                command.push(json::Value::string(arg));
            item.set("command", command);
        }
        list.push(item);
    }
    root.set("apps", list);
    return json::serialize(root);
}

bool Profile::fromJson(const std::string &text, Profile *out, std::string *error)
{
    if (!out)
        return fail(error, "Output profile pointer is null.");
    json::Value root;
    if (!json::parse(text, &root, error))
        return false;
    int version = 0;
    if (!root.isObject() || !json::readInt(root.find("version"), &version) || version != 1)
        return fail(error, "Unsupported profile version.");
    for (const auto &member : root.asObject()) {
        const auto &key = member.first;
        if (key != "version" && key != "restart" && key != "textSize" && key != "layout" && key != "apps")
            return fail(error, "Unknown profile field '" + key + "'.");
    }

    Profile candidate;
    if (const json::Value *restart = root.find("restart")) {
        if (!restart->isBool())
            return fail(error, "'restart' must be true or false.");
        candidate.restart = restart->asBool();
    }
    if (const json::Value *size = root.find("textSize")) {
        const double v = size->isNumber() ? size->asNumber() : -1;
        if (v != 0 && (v < 8 || v > 400 || v != static_cast<int>(v)))
            return fail(error, "'textSize' must be a whole number of pixels, 8 to 400 (or 0: from the screen).");
        candidate.textSize = static_cast<int>(v);
    }
    const json::Value *layout = root.find("layout");
    if (!layout)
        return fail(error, "Profile has no layout.");
    if (!LayoutModel::fromJsonValue(*layout, &candidate.layout, error))
        return false;

    if (const json::Value *apps = root.find("apps")) {
        if (!apps->isArray())
            return fail(error, "'apps' must be a list.");
        for (const auto &item : apps->asArray()) {
            if (!item.isObject())
                return fail(error, "App entry is not an object.");
            AppSpec app;
            if (!json::readInt(item.find("cell"), &app.cell))
                return fail(error, "App entry has no valid 'cell'.");
            if (const json::Value *name = item.find("name")) {
                if (!name->isString())
                    return fail(error, "App 'name' must be a string.");
                app.name = name->asString();
            }
            const json::Value *appId = item.find("app");
            const json::Value *command = item.find("command");
            if ((appId != nullptr) == (command != nullptr))
                return fail(error, "App for cell " + std::to_string(app.cell) +
                                       " needs exactly one of 'app' or 'command'.");
            if (appId) {
                if (!appId->isString())
                    return fail(error, "App 'app' must be a catalog id string.");
                app.appId = appId->asString();
                candidate.apps.push_back(std::move(app));
                continue;
            }
            if (!command->isArray())
                return fail(error, "App entry has no 'command' list.");
            for (const auto &arg : command->asArray()) {
                if (!arg.isString())
                    return fail(error, "App command items must be strings.");
                app.command.push_back(arg.asString());
            }
            candidate.apps.push_back(std::move(app));
        }
    }
    if (!candidate.validate(error))
        return false;
    *out = std::move(candidate);
    return true;
}

} // namespace ww
