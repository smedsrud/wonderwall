#pragma once

// Cell lifecycle shared by every platform: start, stop, restart with
// back-off, crash-loop protection and the text control protocol.
// Standard library only; time is passed in, so all of it is unit tested.
//
// The platform supplies a ProcessBackend that knows how to start a cell's
// process tree, ask it to close and kill it, and reports back with
// Supervisor::onExited() once *every* process of the cell is gone.

#include "core/profile/profile.h"

#include <chrono>
#include <deque>
#include <string>
#include <vector>

namespace ww {

using Clock = std::chrono::steady_clock;

class ProcessBackend
{
public:
    virtual ~ProcessBackend() = default;
    // Start the cell's application. Return false (with a reason) if it could
    // not be started at all; onExited() is then not expected.
    virtual bool start(int cellId, const std::vector<std::string> &argv, std::string *error) = 0;
    // Ask the application to close (SIGTERM / WM_CLOSE).
    virtual void requestStop(int cellId) = 0;
    // Kill the cell's whole process tree now.
    virtual void forceStop(int cellId) = 0;
};

enum class CellState {
    Empty,    // no application configured
    Stopped,  // stopped by the operator, or not started yet
    Running,
    Stopping, // asked to close, waiting for the tree to exit
    Waiting,  // exited unexpectedly, restart scheduled
    Exited,   // exited, no restart policy
    Failed,   // crash loop or cannot start; needs the operator
};

const char *stateName(CellState state) noexcept;

struct SupervisorOptions
{
    std::chrono::milliseconds stopTimeout{3000};
    std::chrono::milliseconds firstBackoff{1000};
    std::chrono::milliseconds maxBackoff{30000};
    int crashLoopCount = 5; // this many unexpected exits ...
    std::chrono::milliseconds crashLoopWindow{60000}; // ... within this window => Failed
    std::chrono::milliseconds stableAfter{30000}; // running this long resets the back-off
};

struct CellStatus
{
    int id = 0;
    CellState state = CellState::Empty;
    int restarts = 0;      // automatic restarts since the operator last started it
    std::string lastError; // why it failed, for Admin View and the log
};

struct Command
{
    // Not "Status": Xlib #defines Status, and the core must coexist with it.
    enum class Kind { Invalid, Start, Stop, Restart, Stoy, Report, Quit };
    enum class Toggle { On, Off, Flip };
    Kind kind = Kind::Invalid;
    int cell = 0;
    Toggle toggle = Toggle::Flip;
    std::string style; // scramble: "static", "v1" .. "v4"; empty = as before
    std::string error;
};

// Parses one control line: "start 2", "stop 2", "restart 2", "scramble on|off|toggle [LOOK]",
// "status", "quit". Strict: unknown words and extra tokens are errors.
Command parseCommand(const std::string &line);

class Supervisor
{
public:
    Supervisor(const Profile &profile, ProcessBackend &backend,
               SupervisorOptions options = SupervisorOptions());

    void startAll(Clock::time_point now);
    void stopAll(Clock::time_point now);
    bool start(int cellId, Clock::time_point now);   // operator start
    bool stop(int cellId, Clock::time_point now);    // operator stop
    bool restart(int cellId, Clock::time_point now); // operator restart
    // The platform kept the cell's application running from before (a Save
    // that did not change it): Running without starting it. Only a Stopped
    // cell with an application; false otherwise.
    bool adopt(int cellId, Clock::time_point now);

    // The platform calls this when the last process of the cell has exited.
    void onExited(int cellId, Clock::time_point now);
    // Call regularly (every ~250 ms): forced kills and scheduled restarts.
    void tick(Clock::time_point now);

    // Handles start/stop/restart commands; returns false for unknown cells.
    bool apply(const Command &command, Clock::time_point now, std::string *error = nullptr);

    const std::vector<CellStatus> &cells() const noexcept { return cells_; }
    const CellStatus *find(int cellId) const noexcept;
    bool allDown() const noexcept; // nothing running or stopping

    // "cell 2 running<extra> restarts=0" — the platform adds e.g. " pid=123".
    std::string statusLine(int cellId, const std::string &extra = {}) const;

private:
    struct Slot
    {
        std::vector<std::string> argv;
        Clock::time_point deadline{};  // force kill (Stopping) or restart (Waiting)
        Clock::time_point startedAt{};
        bool operatorStop = false;
        std::deque<Clock::time_point> recentExits;
    };

    CellStatus *findMutable(int cellId) noexcept;
    Slot &slot(const CellStatus &cell) { return slots_[static_cast<std::size_t>(&cell - cells_.data())]; }
    bool launch(CellStatus &cell, Clock::time_point now);
    void scheduleRestart(CellStatus &cell, Clock::time_point now, const std::string &reason);
    std::chrono::milliseconds backoffFor(int restarts) const;

    ProcessBackend &backend_;
    SupervisorOptions options_;
    bool restartPolicy_;
    std::vector<CellStatus> cells_;
    std::vector<Slot> slots_;
};

} // namespace ww
