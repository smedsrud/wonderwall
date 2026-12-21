#include "core/supervisor/supervisor.h"

#include "core/image/image.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <sstream>

namespace ww {

const char *stateName(CellState state) noexcept
{
    switch (state) {
    case CellState::Empty: return "empty";
    case CellState::Stopped: return "stopped";
    case CellState::Running: return "running";
    case CellState::Stopping: return "stopping";
    case CellState::Waiting: return "waiting";
    case CellState::Exited: return "exited";
    case CellState::Failed: return "failed";
    }
    return "unknown";
}

namespace {
bool parseCellNumber(const std::string &token, int *out)
{
    if (token.empty() || token.size() > 6)
        return false;
    const char *end = token.data() + token.size();
    const auto [stop, problem] = std::from_chars(token.data(), end, *out);
    return problem == std::errc() && stop == end && *out > 0;
}
}

Command parseCommand(const std::string &line)
{
    std::istringstream in(line);
    std::vector<std::string> words;
    std::string word;
    while (in >> word && words.size() < 4)
        words.push_back(word);

    Command command;
    const auto error = [&](const std::string &message) {
        command.kind = Command::Kind::Invalid;
        command.error = message;
        return command;
    };
    if (words.empty())
        return error("empty command");
    const std::string &verb = words[0];
    if (verb == "start" || verb == "stop" || verb == "restart") {
        if (words.size() != 2 || !parseCellNumber(words[1], &command.cell))
            return error("usage: " + verb + " CELL");
        command.kind = verb == "start" ? Command::Kind::Start
                       : verb == "stop" ? Command::Kind::Stop
                                        : Command::Kind::Restart;
        return command;
    }
    if (verb == "scramble" || verb == "stoy") { // "stoy" is the old name
        // scramble on [LOOK]: the whole screen; LOOK static or v1 .. v4 (lite:
        // static). (Single cells are scrambled in the profile: config scramble
        // CELL LOOK.)
        const std::string usage = image::kMaxStoyLook > 0 ? "usage: scramble on|off|toggle [static|v1 .. v4]"
                                                           : "usage: scramble on|off|toggle [static]";
        if (words.size() < 2 || words.size() > 3)
            return error(usage);
        if (words[1] == "on") command.toggle = Command::Toggle::On;
        else if (words[1] == "off") command.toggle = Command::Toggle::Off;
        else if (words[1] == "toggle") command.toggle = Command::Toggle::Flip;
        else return error(usage);
        if (words.size() == 3) {
            const std::string &w = words[2];
            image::StoyStyle style{};
            const bool look = image::parseStoyStyle(w, &style); // static, v1 .. v4 (lite: static)
            if (words[1] == "off" || !look)
                return error(usage);
            command.style = w;
        }
        command.kind = Command::Kind::Stoy;
        return command;
    }
    if ((verb == "status" || verb == "quit") && words.size() == 1) {
        command.kind = verb == "status" ? Command::Kind::Report : Command::Kind::Quit;
        return command;
    }
    return error("unknown command '" + verb + "'");
}

Supervisor::Supervisor(const Profile &profile, ProcessBackend &backend, SupervisorOptions options)
    : backend_(backend), options_(options), restartPolicy_(profile.restart)
{
    for (const auto &layoutCell : profile.layout.cells()) {
        CellStatus cell;
        cell.id = layoutCell.id;
        Slot s;
        if (const AppSpec *app = profile.appForCell(layoutCell.id)) {
            s.argv = app->command;
            cell.state = CellState::Stopped;
            if (!app->problem.empty() || app->command.empty()) {
                // Unresolved catalog app or forbidden command: show, never run.
                cell.state = CellState::Failed;
                cell.lastError = app->problem.empty() ? "no command" : app->problem;
            }
        }
        cells_.push_back(cell);
        slots_.push_back(std::move(s));
    }
}

CellStatus *Supervisor::findMutable(int cellId) noexcept
{
    for (auto &cell : cells_) {
        if (cell.id == cellId)
            return &cell;
    }
    return nullptr;
}

const CellStatus *Supervisor::find(int cellId) const noexcept
{
    for (const auto &cell : cells_) {
        if (cell.id == cellId)
            return &cell;
    }
    return nullptr;
}

std::chrono::milliseconds Supervisor::backoffFor(int restarts) const
{
    auto backoff = options_.firstBackoff;
    for (int i = 0; i < restarts && backoff < options_.maxBackoff; ++i)
        backoff *= 2;
    return std::min(backoff, options_.maxBackoff);
}

bool Supervisor::launch(CellStatus &cell, Clock::time_point now)
{
    Slot &s = slot(cell);
    std::string error;
    if (!backend_.start(cell.id, s.argv, &error)) {
        s.startedAt = {};
        ++cell.restarts;
        scheduleRestart(cell, now, error.empty() ? "could not start" : error);
        return false;
    }
    cell.state = CellState::Running;
    s.startedAt = now;
    s.operatorStop = false;
    s.deadline = {};
    return true;
}

void Supervisor::scheduleRestart(CellStatus &cell, Clock::time_point now, const std::string &reason)
{
    Slot &s = slot(cell);
    cell.lastError = reason;
    for (char &c : cell.lastError) {
        if (c == '\n' || c == '\r' || c == '"')
            c = ' '; // keep the status file one line per cell
    }
    s.recentExits.push_back(now);
    while (!s.recentExits.empty() && now - s.recentExits.front() > options_.crashLoopWindow)
        s.recentExits.pop_front();
    if (static_cast<int>(s.recentExits.size()) >= options_.crashLoopCount) {
        cell.state = CellState::Failed;
        cell.lastError = "crash loop: " + reason;
        s.deadline = {};
        return;
    }
    if (!restartPolicy_) {
        cell.state = CellState::Exited;
        s.deadline = {};
        return;
    }
    cell.state = CellState::Waiting;
    s.deadline = now + backoffFor(std::max(0, cell.restarts - 1)); // 1 s, 2 s, 4 s ...
}

void Supervisor::startAll(Clock::time_point now)
{
    for (auto &cell : cells_) {
        if (cell.state == CellState::Stopped)
            launch(cell, now);
    }
}

void Supervisor::stopAll(Clock::time_point now)
{
    for (auto &cell : cells_)
        stop(cell.id, now);
}

bool Supervisor::start(int cellId, Clock::time_point now)
{
    CellStatus *cell = findMutable(cellId);
    if (!cell || cell->state == CellState::Empty || slot(*cell).argv.empty())
        return false;
    if (cell->state == CellState::Running || cell->state == CellState::Stopping)
        return true; // already up, or on its way down: nothing to do
    Slot &s = slot(*cell);
    cell->restarts = 0; // an operator start is a fresh start
    cell->lastError.clear();
    s.recentExits.clear();
    launch(*cell, now);
    return true;
}

bool Supervisor::adopt(int cellId, Clock::time_point now)
{
    CellStatus *cell = findMutable(cellId);
    if (!cell || cell->state != CellState::Stopped || slot(*cell).argv.empty())
        return false;
    Slot &s = slot(*cell);
    cell->state = CellState::Running;
    s.startedAt = now;
    s.operatorStop = false;
    s.deadline = {};
    return true;
}

bool Supervisor::stop(int cellId, Clock::time_point now)
{
    CellStatus *cell = findMutable(cellId);
    if (!cell || cell->state == CellState::Empty)
        return false;
    Slot &s = slot(*cell);
    s.operatorStop = true;
    if (cell->state == CellState::Running) {
        cell->state = CellState::Stopping;
        s.deadline = now + options_.stopTimeout;
        backend_.requestStop(cell->id);
    } else if (cell->state != CellState::Stopping) {
        cell->state = CellState::Stopped; // cancels a scheduled restart
        s.deadline = {};
    }
    return true;
}

bool Supervisor::restart(int cellId, Clock::time_point now)
{
    CellStatus *cell = findMutable(cellId);
    if (!cell || cell->state == CellState::Empty || slot(*cell).argv.empty())
        return false;
    if (cell->state == CellState::Running || cell->state == CellState::Stopping) {
        stop(cellId, now);
        slot(*cell).operatorStop = false; // come back up once it has exited
        cell->restarts = 0;
        slot(*cell).recentExits.clear();
        return true;
    }
    return start(cellId, now);
}

void Supervisor::onExited(int cellId, Clock::time_point now)
{
    CellStatus *cell = findMutable(cellId);
    if (!cell || (cell->state != CellState::Running && cell->state != CellState::Stopping))
        return; // stale or duplicate notification
    Slot &s = slot(*cell);
    const bool wasStopping = cell->state == CellState::Stopping;
    s.deadline = {};
    if (wasStopping && s.operatorStop) {
        cell->state = CellState::Stopped;
        return;
    }
    if (wasStopping) { // restart requested by the operator
        launch(*cell, now);
        return;
    }
    // A run that stayed up long enough proves the app works: reset back-off.
    if (now - s.startedAt >= options_.stableAfter) {
        cell->restarts = 0;
        s.recentExits.clear();
    }
    ++cell->restarts;
    scheduleRestart(*cell, now, "exited unexpectedly");
}

void Supervisor::tick(Clock::time_point now)
{
    for (auto &cell : cells_) {
        Slot &s = slot(cell);
        if (s.deadline == Clock::time_point{} || now < s.deadline)
            continue;
        if (cell.state == CellState::Stopping) {
            backend_.forceStop(cell.id);
            s.deadline = {}; // onExited() follows once the tree is gone
        } else if (cell.state == CellState::Waiting) {
            launch(cell, now);
        }
    }
}

bool Supervisor::apply(const Command &command, Clock::time_point now, std::string *error)
{
    bool ok = true;
    switch (command.kind) {
    case Command::Kind::Start: ok = start(command.cell, now); break;
    case Command::Kind::Stop: ok = stop(command.cell, now); break;
    case Command::Kind::Restart: ok = restart(command.cell, now); break;
    default: return true; // not a cell command
    }
    if (!ok && error)
        *error = "cell " + std::to_string(command.cell) + " has no application";
    return ok;
}

bool Supervisor::allDown() const noexcept
{
    for (const auto &cell : cells_) {
        if (cell.state == CellState::Running || cell.state == CellState::Stopping)
            return false;
    }
    return true;
}

std::string Supervisor::statusLine(int cellId, const std::string &extra) const
{
    const CellStatus *cell = find(cellId);
    if (!cell)
        return {};
    std::string line = "cell " + std::to_string(cell->id) + " " + stateName(cell->state) + extra +
                       " restarts=" + std::to_string(cell->restarts);
    if (!cell->lastError.empty() && cell->state != CellState::Running)
        line += " error=\"" + cell->lastError + "\"";
    return line;
}

} // namespace ww
