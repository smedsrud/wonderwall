// WonderWall for Ubuntu: WonderWall is the X11 window manager.
//
// It owns the X11 session and places real, interactive application windows
// in grid cells, using nothing but libc and libX11.
//
// Current scope: layout and apps from a WonderWall profile (JSON),
// process-group start/stop/restart, F10 recovery hotkey, STOY privacy mask,
// transient/dialog handling, fullscreen-request containment, click-to-focus,
// and a line-based control FIFO used by tests and a future Admin View.
//
// No Qt, no toolkit, no extra libraries.

#include "core/profile/profile.h"
#include "core/settings/settings.h"
#include "core/supervisor/supervisor.h"
#include "platform/fs/native_file_system.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Clock = ww::Clock;

struct Rect { int x, y, w, h; };

ww::Profile profile;
ww::ProfileSource profileSource = ww::ProfileSource::Default;
std::string profileProblem;
std::string settingsLine = "settings missing";

// Platform side of a cell. Lifecycle (state, restarts, back-off, crash loop)
// lives in the shared ww::Supervisor.
struct Cell {
    int id = 0;                    // layout cell id from the profile
    pid_t pid = 0;                 // process-group leader while running, else 0
    Window tiled = None;           // primary window shown in the cell
};

struct Client {
    Window window = None;
    int cell = -1;                 // index into cells, -1 = unknown
    bool tiled = false;            // false = floating (dialog, extra window)
};

Display *dpy = nullptr;
Window root = None;
int screenW = 0, screenH = 0;
Window stoyMask = None;
bool stoyOn = false;
bool otherWmRunning = false;
int sigPipe[2] = {-1, -1};
int controlFd = -1;
std::string controlPath;
std::vector<Cell> cells;
std::map<Window, Client> clients;

// Every process descended from a cell, keyed by pid. The start time guards
// against PID reuse. Orphans re-parent to us (child subreaper), so this map
// is what still ties them to their cell after their parent is gone.
struct Tracked { int cell; unsigned long long start; };
std::map<pid_t, Tracked> tracked;

Atom aNetWmPid, aNetWmState, aNetWmStateFullscreen;

void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    std::fprintf(stderr, "[wonderwall] ");
    std::vfprintf(stderr, fmt, args);
    std::fprintf(stderr, "\n");
    va_end(args);
}

std::string quoteFree(std::string text)
{
    for (char &c : text) {
        if (c == '"' || c == '\n' || c == '\r')
            c = ' ';
    }
    return text;
}

int startupErrorHandler(Display *, XErrorEvent *event)
{
    if (event->error_code == BadAccess)
        otherWmRunning = true;
    return 0;
}

// Windows vanish all the time (an app closes while we configure it); that
// must never take the window manager down.
int runtimeErrorHandler(Display *, XErrorEvent *event)
{
    if (event->error_code != BadWindow && event->error_code != BadMatch &&
        event->error_code != BadDrawable) {
        char text[128];
        XGetErrorText(dpy, event->error_code, text, sizeof text);
        log("X error ignored: %s (request %d)", text, event->request_code);
    }
    return 0;
}

void onSignal(int sig)
{
    const unsigned char byte = static_cast<unsigned char>(sig);
    const int saved = errno;
    [[maybe_unused]] ssize_t n = write(sigPipe[1], &byte, 1);
    errno = saved;
}

Rect cellRect(const Cell &cell)
{
    const ww::Rect r = profile.layout.cellRect(cell.id, {0, 0, screenW, screenH});
    return {r.x, r.y, r.width, r.height};
}

struct ProcStat { pid_t ppid = 0; unsigned long long start = 0; };

bool readProcStat(pid_t pid, ProcStat *out)
{
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(stat, line))
        return false;
    // Field 2 (comm) may contain spaces and ')'; real fields follow the last ')'.
    const auto close = line.rfind(')');
    if (close == std::string::npos || close + 2 >= line.size())
        return false;
    std::istringstream rest(line.substr(close + 2));
    std::string field;
    for (int index = 3; rest >> field; ++index) {
        if (index == 4)
            out->ppid = static_cast<pid_t>(std::stol(field));
        if (index == 22) {
            out->start = std::stoull(field);
            return true;
        }
    }
    return false;
}

pid_t parentOf(pid_t pid)
{
    ProcStat stat;
    return readProcStat(pid, &stat) ? stat.ppid : 0;
}

// Refresh `tracked` from /proc. Cheap: one small file per process.
void scanProcesses()
{
    std::map<pid_t, ProcStat> live;
    if (DIR *dir = opendir("/proc")) {
        while (dirent *entry = readdir(dir)) {
            char *end = nullptr;
            const long pid = std::strtol(entry->d_name, &end, 10);
            ProcStat stat;
            if (pid > 0 && *end == '\0' && readProcStat(static_cast<pid_t>(pid), &stat))
                live[static_cast<pid_t>(pid)] = stat;
        }
        closedir(dir);
    }
    // Forget processes that exited or whose PID was reused.
    for (auto it = tracked.begin(); it != tracked.end();) {
        const auto found = live.find(it->first);
        if (found == live.end() || found->second.start != it->second.start)
            it = tracked.erase(it);
        else
            ++it;
    }
    for (size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].pid > 0 && live.count(cells[i].pid))
            tracked[cells[i].pid] = {static_cast<int>(i), live[cells[i].pid].start};
    }
    // Propagate cell ownership down the tree until nothing changes.
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto &[pid, stat] : live) {
            if (tracked.count(pid))
                continue;
            const auto parent = tracked.find(stat.ppid);
            if (parent != tracked.end()) {
                tracked[pid] = {parent->second.cell, stat.start};
                changed = true;
            }
        }
    }
}

// Signal everything that belongs to a cell: its process group plus every
// tracked descendant, including those that called setsid() to escape.
void signalCellTree(int cellIndex, int sig)
{
    if (cells[cellIndex].pid > 0)
        kill(-cells[cellIndex].pid, sig);
    for (const auto &[pid, info] : tracked) {
        ProcStat stat;
        if (info.cell == cellIndex && readProcStat(pid, &stat) && stat.start == info.start)
            kill(pid, sig);
    }
}

pid_t windowPid(Window window)
{
    Atom type;
    int format;
    unsigned long count, after;
    unsigned char *data = nullptr;
    pid_t pid = 0;
    if (XGetWindowProperty(dpy, window, aNetWmPid, 0, 1, False, XA_CARDINAL, &type, &format,
                           &count, &after, &data) == Success && data) {
        if (type == XA_CARDINAL && format == 32 && count == 1)
            pid = static_cast<pid_t>(*reinterpret_cast<unsigned long *>(data));
        XFree(data);
    }
    return pid;
}

// Map a window to the cell whose process tree owns it. Browsers and launchers
// open windows from child processes, so walk up the parent chain.
int cellForWindow(Window window)
{
    pid_t pid = windowPid(window);
    for (int depth = 0; pid > 1 && depth < 32; ++depth) {
        for (size_t i = 0; i < cells.size(); ++i) {
            if (cells[i].pid > 0 && cells[i].pid == pid)
                return static_cast<int>(i);
        }
        pid = parentOf(pid);
    }
    // Fallback for clients that do not set _NET_WM_PID: the first running
    // cell that still waits for its window.
    for (size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].pid > 0 && cells[i].tiled == None)
            return static_cast<int>(i);
    }
    return -1;
}

void sendConfigureNotify(Window window, const Rect &r)
{
    XConfigureEvent event{};
    event.type = ConfigureNotify;
    event.display = dpy;
    event.event = window;
    event.window = window;
    event.x = r.x;
    event.y = r.y;
    event.width = r.w;
    event.height = r.h;
    event.border_width = 0;
    event.above = None;
    event.override_redirect = False;
    XSendEvent(dpy, window, False, StructureNotifyMask, reinterpret_cast<XEvent *>(&event));
}

Rect floatingRect(Window window, const Rect &area)
{
    XWindowAttributes attrs{};
    int w = area.w * 2 / 3, h = area.h * 2 / 3;
    if (XGetWindowAttributes(dpy, window, &attrs)) {
        w = std::min(std::max(attrs.width, 1), area.w);
        h = std::min(std::max(attrs.height, 1), area.h);
    }
    return {area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h};
}

void applyGeometry(const Client &client)
{
    if (client.cell < 0)
        return;
    const Rect area = cellRect(cells[client.cell]);
    const Rect r = client.tiled ? area : floatingRect(client.window, area);
    XSetWindowBorderWidth(dpy, client.window, 0);
    XMoveResizeWindow(dpy, client.window, r.x, r.y, static_cast<unsigned>(r.w),
                      static_cast<unsigned>(r.h));
    sendConfigureNotify(client.window, r);
}

void raiseStoy()
{
    if (stoyOn)
        XRaiseWindow(dpy, stoyMask);
}

void setStoy(bool on)
{
    stoyOn = on;
    if (on) {
        XMapRaised(dpy, stoyMask);
    } else {
        XUnmapWindow(dpy, stoyMask);
    }
    XFlush(dpy);
    log("STOY %s", on ? "on" : "off");
}

void focus(Window window)
{
    XSetInputFocus(dpy, window, RevertToPointerRoot, CurrentTime);
}

void manage(Window window)
{
    XWindowAttributes attrs{};
    if (!XGetWindowAttributes(dpy, window, &attrs) || attrs.override_redirect)
        return;

    Client client;
    client.window = window;

    Window owner = None;
    if (XGetTransientForHint(dpy, window, &owner) && clients.count(owner)) {
        client.cell = clients[owner].cell;
        client.tiled = false;
    } else {
        client.cell = cellForWindow(window);
        client.tiled = client.cell >= 0 && cells[client.cell].tiled == None;
    }
    if (client.cell < 0 && !cells.empty())
        client.cell = 0; // unknown window: contain it in the first cell
    if (client.tiled)
        cells[client.cell].tiled = window;

    clients[window] = client;
    XSelectInput(dpy, window, StructureNotifyMask | PropertyChangeMask);
    XGrabButton(dpy, AnyButton, AnyModifier, window, False, ButtonPressMask, GrabModeSync,
                GrabModeAsync, None, None);
    applyGeometry(client);
    XMapWindow(dpy, window);
    if (!client.tiled)
        XRaiseWindow(dpy, window);
    raiseStoy();
    focus(window);
    log("managed window 0x%lx in cell %d (%s)", window,
        client.cell >= 0 ? cells[client.cell].id : -1, client.tiled ? "tiled" : "floating");
}

void unmanage(Window window)
{
    const auto it = clients.find(window);
    if (it == clients.end())
        return;
    if (it->second.cell >= 0 && cells[it->second.cell].tiled == window) {
        cells[it->second.cell].tiled = None;
        // Promote another window of the same cell, if any.
        for (auto &[other, client] : clients) {
            if (other != window && client.cell == it->second.cell) {
                client.tiled = true;
                cells[client.cell].tiled = other;
                applyGeometry(client);
                break;
            }
        }
    }
    clients.erase(it);
}

Cell *findCell(int id)
{
    for (auto &cell : cells) {
        if (cell.id == id)
            return &cell;
    }
    return nullptr;
}

int indexOf(const Cell &cell)
{
    return static_cast<int>(&cell - cells.data());
}

class X11Backend final : public ww::ProcessBackend
{
public:
    bool start(int cellId, const std::vector<std::string> &command, std::string *error) override
    {
        Cell *cell = findCell(cellId);
        if (!cell || command.empty())
            return false;
        // The child reports a failed exec through this pipe; a successful exec
        // closes it (O_CLOEXEC), so the parent reads 0 bytes.
        int report[2];
        if (pipe2(report, O_CLOEXEC) != 0) {
            *error = std::string("pipe: ") + std::strerror(errno);
            return false;
        }
        const pid_t pid = fork();
        if (pid < 0) {
            *error = std::string("fork: ") + std::strerror(errno);
            close(report[0]);
            close(report[1]);
            return false;
        }
        if (pid == 0) {
            close(report[0]);
            setsid(); // own process group, so stop can signal the whole tree
            sigset_t none;
            sigemptyset(&none);
            sigprocmask(SIG_SETMASK, &none, nullptr);
            std::vector<char *> argv;
            for (const auto &arg : command)
                argv.push_back(const_cast<char *>(arg.c_str()));
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            const int code = errno;
            [[maybe_unused]] ssize_t n = write(report[1], &code, sizeof code);
            _exit(127);
        }
        close(report[1]);
        int childErrno = 0;
        ssize_t n;
        do {
            n = read(report[0], &childErrno, sizeof childErrno);
        } while (n < 0 && errno == EINTR);
        close(report[0]);
        if (n == static_cast<ssize_t>(sizeof childErrno)) {
            waitpid(pid, nullptr, 0);
            *error = command[0] + ": " + std::strerror(childErrno);
            log("cell %d: cannot start %s", cellId, error->c_str());
            return false;
        }
        cell->pid = pid;
        log("cell %d: started pid %d (%s)", cellId, pid, command[0].c_str());
        return true;
    }

    void requestStop(int cellId) override
    {
        if (Cell *cell = findCell(cellId)) {
            scanProcesses();
            signalCellTree(indexOf(*cell), SIGTERM);
            log("cell %d: stopping process tree of %d", cellId, cell->pid);
        }
    }

    void forceStop(int cellId) override
    {
        if (Cell *cell = findCell(cellId)) {
            scanProcesses();
            signalCellTree(indexOf(*cell), SIGKILL);
            log("cell %d: forced kill", cellId);
        }
    }
};

X11Backend backend;
std::unique_ptr<ww::Supervisor> supervisor;

void reapChildren()
{
    int status = 0;
    pid_t pid;
    // As child subreaper we also reap orphaned grandchildren here.
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (auto &cell : cells) {
            if (cell.pid <= 0 || cell.pid != pid)
                continue;
            // Leader is gone; take the rest of the cell's tree with it so a
            // restart never runs next to leftovers of the previous instance.
            signalCellTree(indexOf(cell), SIGKILL);
            log("cell %d: process %d exited (status %d)", cell.id, pid,
                WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status));
            cell.pid = 0;
            cell.tiled = None;
            supervisor->onExited(cell.id, Clock::now());
        }
    }
}

void runTimers()
{
    const auto now = Clock::now();
    static Clock::time_point nextScan{};
    if (now >= nextScan) {
        scanProcesses();
        nextScan = now + std::chrono::milliseconds(250);
    }
    supervisor->tick(now);
}

void writeStatus()
{
    if (controlPath.empty())
        return;
    const std::string path = controlPath + ".status";
    const std::string tmp = path + ".tmp";
    FILE *file = std::fopen(tmp.c_str(), "w");
    if (!file)
        return;
    const std::string problem = quoteFree(profileProblem);
    std::fprintf(file, "profile %s%s%s%s\n", ww::sourceName(profileSource),
                 problem.empty() ? "" : " error=\"", problem.c_str(), problem.empty() ? "" : "\"");
    std::fprintf(file, "%s\n", settingsLine.c_str());
    std::fprintf(file, "stoy %s\n", stoyOn ? "on" : "off");
    for (const auto &cell : cells) {
        char extra[64];
        std::snprintf(extra, sizeof extra, " pid=%d window=0x%lx", cell.pid, cell.tiled);
        std::fprintf(file, "%s\n", supervisor->statusLine(cell.id, extra).c_str());
    }
    std::fclose(file);
    std::rename(tmp.c_str(), path.c_str()); // atomic replace
}

bool handleCommand(const std::string &line)
{
    const ww::Command command = ww::parseCommand(line);
    switch (command.kind) {
    case ww::Command::Kind::Invalid:
        log("control: %s", command.error.c_str());
        return true;
    case ww::Command::Kind::Quit:
        return false;
    case ww::Command::Kind::Stoy:
        setStoy(command.toggle == ww::Command::Toggle::On ||
                (command.toggle == ww::Command::Toggle::Flip && !stoyOn));
        return true;
    case ww::Command::Kind::Report:
        writeStatus();
        return true;
    default: {
        std::string error;
        if (!supervisor->apply(command, Clock::now(), &error))
            log("control: %s", error.c_str());
        return true;
    }
    }
}

bool readControl(std::string *buffer)
{
    char chunk[512];
    ssize_t n;
    bool keepRunning = true;
    while ((n = read(controlFd, chunk, sizeof chunk)) > 0) {
        buffer->append(chunk, static_cast<size_t>(n));
        if (buffer->size() > 4096) // control lines are tiny; drop garbage
            buffer->clear();
    }
    size_t newline;
    while ((newline = buffer->find('\n')) != std::string::npos) {
        keepRunning = handleCommand(buffer->substr(0, newline)) && keepRunning;
        buffer->erase(0, newline + 1);
    }
    return keepRunning;
}

void grabKey(KeySym sym)
{
    const KeyCode code = XKeysymToKeycode(dpy, sym);
    // Grab with and without NumLock/CapsLock so the hotkey always works.
    const unsigned modifiers[] = {0u, Mod2Mask, LockMask, Mod2Mask | LockMask};
    for (unsigned mods : modifiers)
        XGrabKey(dpy, code, mods, root, True, GrabModeAsync, GrabModeAsync);
}

bool isFullscreenRequest(const XClientMessageEvent &event)
{
    return event.message_type == aNetWmState &&
           (static_cast<Atom>(event.data.l[1]) == aNetWmStateFullscreen ||
            static_cast<Atom>(event.data.l[2]) == aNetWmStateFullscreen);
}

void handleEvent(XEvent &event)
{
    switch (event.type) {
    case MapRequest:
        if (!clients.count(event.xmaprequest.window))
            manage(event.xmaprequest.window);
        else
            XMapWindow(dpy, event.xmaprequest.window);
        break;
    case ConfigureRequest: {
        const auto &req = event.xconfigurerequest;
        const auto it = clients.find(req.window);
        if (it != clients.end()) {
            // Managed windows never choose their own geometry.
            applyGeometry(it->second);
        } else {
            XWindowChanges changes{};
            changes.x = req.x;
            changes.y = req.y;
            changes.width = req.width;
            changes.height = req.height;
            changes.border_width = req.border_width;
            changes.sibling = req.above;
            changes.stack_mode = req.detail;
            XConfigureWindow(dpy, req.window, static_cast<unsigned>(req.value_mask), &changes);
        }
        break;
    }
    case MapNotify:
        raiseStoy();
        break;
    case UnmapNotify:
        if (event.xunmap.event == root || clients.count(event.xunmap.window))
            unmanage(event.xunmap.window);
        break;
    case DestroyNotify:
        unmanage(event.xdestroywindow.window);
        break;
    case ClientMessage:
        if (isFullscreenRequest(event.xclient)) {
            const auto it = clients.find(event.xclient.window);
            if (it != clients.end())
                applyGeometry(it->second); // contain fullscreen inside the cell
        }
        break;
    case ButtonPress:
        focus(event.xbutton.window);
        if (!clients[event.xbutton.window].tiled)
            XRaiseWindow(dpy, event.xbutton.window);
        raiseStoy();
        XAllowEvents(dpy, ReplayPointer, CurrentTime);
        break;
    case KeyPress: {
        const KeySym sym = XLookupKeysym(&event.xkey, 0);
        if (sym == XK_F10) {
            // Recovery path: always reachable, even with STOY on.
            log("F10: recovery to Admin View requested");
            setStoy(false);
        } else if (sym == XK_F9) {
            setStoy(!stoyOn);
        }
        break;
    }
    default:
        break;
    }
}

void usage()
{
    std::fprintf(stderr, "usage: wonderwall --profile FILE.json [--settings FILE.json] [--control FIFO]\n"
                         "Settings default to settings.json next to the profile.\n");
}

std::string defaultSettingsPath(const std::string &profilePath)
{
    const auto slash = profilePath.find_last_of('/');
    return (slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1)) +
           "settings.json";
}

// Resolve catalog apps and enforce the allowlist; must run before the
// supervisor is created.
void applySettings(const std::string &path)
{
    ww::NativeFileSystem fs;
    const ww::LoadedSettings loaded = ww::loadSettings(fs, path);
    if (!loaded.problem.empty()) {
        log("settings: %s (failing closed: nothing outside the catalog starts)",
            loaded.problem.c_str());
        settingsLine = "settings broken error=\"" + quoteFree(loaded.problem) + "\"";
    } else if (loaded.found) {
        settingsLine = "settings ok apps=" + std::to_string(loaded.settings.apps.size()) +
                       (loaded.settings.allowCustomCommands ? " custom=allowed" : " custom=denied");
    }
    ww::resolveApps(&profile, loaded.settings);
    for (const auto &warning : ww::lintProfile(profile))
        log("warning: %s", warning.c_str());
}

void loadProfileOrFallback(const std::string &path)
{
    ww::NativeFileSystem fs;
    ww::LoadedProfile loaded = ww::loadProfile(fs, path);
    profile = std::move(loaded.profile);
    profileSource = loaded.source;
    for (const auto &problem : loaded.problems)
        log("profile: %s", problem.c_str());
    if (loaded.needsAdmin()) {
        profileProblem = loaded.problems.empty() ? std::string() : loaded.problems.front();
        log("profile: using %s profile; Admin View is needed", ww::sourceName(loaded.source));
    }
}

} // namespace

int main(int argc, char **argv)
{
    std::string profilePath, settingsPath;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--profile" && i + 1 < argc) {
            profilePath = argv[++i];
        } else if (arg == "--settings" && i + 1 < argc) {
            settingsPath = argv[++i];
        } else if (arg == "--control" && i + 1 < argc) {
            controlPath = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (profilePath.empty()) {
        usage();
        return 2;
    }
    // Never a black screen: a broken profile falls back to the last good one,
    // or to a safe default, and the status says so.
    loadProfileOrFallback(profilePath);
    applySettings(settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath);

    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        log("cannot open display");
        return 1;
    }
    fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC); // children must not inherit it
    root = DefaultRootWindow(dpy);
    screenW = DisplayWidth(dpy, DefaultScreen(dpy));
    screenH = DisplayHeight(dpy, DefaultScreen(dpy));

    XSetErrorHandler(startupErrorHandler);
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | KeyPressMask);
    XSync(dpy, False);
    if (otherWmRunning) {
        log("another window manager is already running");
        return 1;
    }
    XSetErrorHandler(runtimeErrorHandler);

    aNetWmPid = XInternAtom(dpy, "_NET_WM_PID", False);
    aNetWmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    aNetWmStateFullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);

    XSetWindowAttributes maskAttrs{};
    maskAttrs.override_redirect = True;
    maskAttrs.background_pixel = BlackPixel(dpy, DefaultScreen(dpy));
    stoyMask = XCreateWindow(dpy, root, 0, 0, static_cast<unsigned>(screenW),
                             static_cast<unsigned>(screenH), 0, CopyFromParent, InputOutput,
                             CopyFromParent, CWOverrideRedirect | CWBackPixel, &maskAttrs);
    XStoreName(dpy, stoyMask, "WonderWall STOY");

    grabKey(XK_F10);
    grabKey(XK_F9);

    // Keep orphaned grandchildren (browser helpers, launchers) attached to us.
    prctl(PR_SET_CHILD_SUBREAPER, 1);

    if (pipe(sigPipe) != 0)
        return 1;
    for (int fd : sigPipe) {
        fcntl(fd, F_SETFL, O_NONBLOCK);
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    struct sigaction action{};
    action.sa_handler = onSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);

    if (!controlPath.empty()) {
        unlink(controlPath.c_str());
        if (mkfifo(controlPath.c_str(), 0600) != 0) {
            log("cannot create control FIFO %s: %s", controlPath.c_str(), std::strerror(errno));
            return 1;
        }
        // O_RDWR keeps a writer open so the FIFO never reports EOF.
        controlFd = open(controlPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    }

    for (const auto &layoutCell : profile.layout.cells()) {
        Cell cell;
        cell.id = layoutCell.id;
        cells.push_back(cell);
    }
    supervisor = std::make_unique<ww::Supervisor>(profile, backend);
    supervisor->startAll(Clock::now()); // argv from the profile: no shell, no splitting
    log("running on %dx%d with %zu cells", screenW, screenH, cells.size());

    std::string controlBuffer;
    bool running = true;
    const int xfd = ConnectionNumber(dpy);
    while (running) {
        XFlush(dpy);
        writeStatus();
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(xfd, &fds);
        FD_SET(sigPipe[0], &fds);
        int maxFd = std::max(xfd, sigPipe[0]);
        if (controlFd >= 0) {
            FD_SET(controlFd, &fds);
            maxFd = std::max(maxFd, controlFd);
        }
        timeval timeout{0, 250000}; // timers: forced kill, restart backoff
        if (XPending(dpy) == 0 && select(maxFd + 1, &fds, nullptr, nullptr, &timeout) < 0 &&
            errno != EINTR)
            break;

        if (FD_ISSET(sigPipe[0], &fds)) {
            unsigned char sig;
            while (read(sigPipe[0], &sig, 1) == 1) {
                if (sig == SIGTERM || sig == SIGINT)
                    running = false;
            }
            reapChildren();
        }
        if (controlFd >= 0 && FD_ISSET(controlFd, &fds))
            running = readControl(&controlBuffer) && running;
        while (XPending(dpy)) {
            XEvent event;
            XNextEvent(dpy, &event);
            handleEvent(event);
        }
        runTimers();
    }

    log("shutting down");
    supervisor->stopAll(Clock::now());
    const auto deadline = Clock::now() + std::chrono::seconds(4);
    while (Clock::now() < deadline && !supervisor->allDown()) {
        reapChildren();
        supervisor->tick(Clock::now()); // forced kill after the stop timeout
        usleep(50000);
    }
    scanProcesses();
    for (size_t i = 0; i < cells.size(); ++i)
        signalCellTree(static_cast<int>(i), SIGKILL);
    if (!controlPath.empty())
        unlink(controlPath.c_str());
    XCloseDisplay(dpy);
    return 0;
}
