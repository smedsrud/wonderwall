// WonderWall for Ubuntu: WonderWall is the X11 window manager.
//
// It owns the X11 session and places real, interactive application windows
// in grid cells, using nothing but libc and libX11.
//
// Current scope: layout and apps from a WonderWall profile (JSON),
// process-group start/stop/restart, F10 recovery hotkey, STOY privacy mask
// (animated TV static), the wall under the apps (logo.png in empty cells,
// the built-in clock), --log FILE,
// transient/dialog handling, fullscreen-request containment, click-to-focus,
// and a line-based control FIFO used by tests and a future Admin View.
//
// No toolkit, no extra libraries.

#include "core/applet/applet.h"
#include "core/version.h"
#include "core/log/changes.h"
#include "core/log/watchdog.h"
#include "core/ui/truetype.h"
#include "core/admin/admin_view.h"
#include "core/cli/config_cli.h"
#include "core/image/image.h"
#include "core/log/log_file.h"
#include "core/profile/profile.h"
#include "core/settings/settings.h"
#include "core/supervisor/supervisor.h"
#include "core/feed/rss.h"
#include "core/ui/clock.h"
#include "core/ui/globe.h"
#include "core/ui/incidents.h"
#include "core/ui/ticker.h"
#include "core/ui/typography.h"
#include "core/layout/fit.h"
#include "platform/fs/native_file_system.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xlibint.h> // _XReply: the SYNC extension's QueryCounter without libXext
#undef min // Xlibint.h defines these as macros
#undef max
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

#include <dirent.h>
#ifdef __GLIBC__
#include <malloc.h> // malloc_trim
#endif
#include <fcntl.h>
#include <sys/file.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <cerrno>
#include <charconv>
#include <string_view>
#include <ctime>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <set>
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
ww::Settings loadedSettings;     // the catalog, for Admin View
std::string settingsPathInUse;   // where loadedSettings came from
std::unique_ptr<ww::Watchdog> watchdog; // says in the log where the main loop hangs, if it does
void beat(const char *phase)
{
    if (watchdog)
        watchdog->beat(phase);
}
std::string profilePathForSave;  // where Admin View saves

// apps/ next to settings.json, the allowlist: the HTML applets (core/applet/applet.h).
std::string appletsFolder()
{
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(settingsPathInUse, ec);
    return ww::appletsFolderFor(ec ? settingsPathInUse : absolute.string());
}
char **originalArgv = nullptr;   // to restart with the saved profile
bool keepRunning = true;
bool restartAfterShutdown = false;

// Platform side of a cell. Lifecycle (state, restarts, back-off, crash loop)
// lives in the shared ww::Supervisor.
struct Cell {
    int id = 0;                    // layout cell id from the profile
    pid_t pid = 0;                 // process-group leader while running, else 0
    Window tiled = None;           // primary window shown in the cell
    bool clock = false;            // the built-in clock is shown (no process)
    bool clockTenths = false;      // ... with tenths of a second
    bool countdown = false;        // the built-in countdown is shown (no process)
    double countdownTarget = 0;    // its target, seconds since 1970
    double countdownWindow = 0;    // seconds over which its digits turn red
    bool incidents = false;        // the built-in "days without incidents" sign is shown
    bool builtinStopped = false;   // a built-in app stopped: reported as an exit on the next reap
    std::shared_ptr<ww::ui::TickerSource> ticker; // the built-in news app ("wonderwall:rss", URL...)
    std::shared_ptr<ww::ui::GlobeSource> globe;   // the built-in globe ("wonderwall:globe", OPTION...)
};

struct Client {
    Window window = None;
    int cell = -1;                 // index into cells, -1 = unknown
    bool tiled = false;            // false = floating (dialog, extra window)
    bool fullscreen = false;       // the app is fullscreen: it fills its cell, never the screen
};

Display *dpy = nullptr;
// The window WonderWall's own windows and the app windows live in: the
// screen's root as the window manager, or the "stage" in embed mode.
Window root = None;
// Embed mode (another window manager runs, or --embed): WonderWall is one
// ordinary window (the stage) in the desktop, and the app windows of its
// cells are taken out of the desktop into it. Inside the stage WonderWall
// is the window manager, just as on a screen of its own.
bool embedMode = false;
bool forceEmbed = false;
Window desktopRoot = None;  // the real root window
Window stage = None;
std::set<Window> adopted;   // app windows taken in from the desktop
std::set<Window> foreign;   // desktop windows already looked at that are not the cells' (asked once)
std::map<Window, std::chrono::steady_clock::time_point> withdrawing; // asked the desktop to let go
int screenW = 0, screenH = 0;
Window stoyMask = None;
bool stoyOn = false;
bool stoyBeforeAdmin = false; // the whole screen was scrambled when Admin View opened: back on when it closes
bool startScrambled = false;  // --scrambled LOOK: after a restart from Save while scrambled
bool otherWmRunning = false;
int sigPipe[2] = {-1, -1};
int controlFd = -1;
std::string controlPath;
std::vector<Cell> cells;
std::map<Window, Client> clients;

// A browser's program has different names on different distributions:
// Ubuntu's snap and Debian call Chromium "chromium", Fedora "chromium-browser".
// A catalog names one; when it is not there, the other names are tried, so one
// catalog works on both. Only the program's name changes, never its arguments.
// Used in the child between fork and exec: a fixed table, nothing allocated.
const char *const *sameProgramNames(const char *program)
{
    static const char *const names[][3] = {
        {"chromium", "chromium-browser", nullptr},
        {"google-chrome", "google-chrome-stable", nullptr},
        {"microsoft-edge", "microsoft-edge-stable", nullptr},
        {"brave-browser", "brave", nullptr},
        {"firefox", "firefox-esr", nullptr},
    };
    for (const auto &row : names)
        for (const char *const *n = row; *n; ++n)
            if (std::strcmp(*n, program) == 0)
                return row;
    return nullptr;
}

struct AdminUi {
    Window window = None;
    Pixmap buffer = None;
    GC gc = nullptr;
    XFontStruct *font = nullptr;
    bool unicodeFont = false; // iso10646 font: draw UCS-2, else Latin-1
    ww::ui::FontMetrics metrics;
    int ascent = 12;
    std::unique_ptr<ww::AdminView> view;
    bool open = false;
    // What admin.buffer shows: a pointer move that changes nothing on
    // screen is not drawn again (TrueType text costs a round trip each).
    ww::ui::DisplayList shown;
    bool painted = false;
};
AdminUi admin;

// The wall: WonderWall's own surface under every app window. Empty cells
// show logo.png (next to the profile), clock cells the built-in clock.
struct WallUi {
    Window window = None;
    Pixmap buffer = None;
    GC gc = nullptr;
    bool dirty = true;
    std::time_t shown = 0;          // the second the clock last showed
    ww::image::Rgba logo;           // decoded logo.png, empty if none
    std::map<std::pair<int, int>, std::pair<Pixmap, std::pair<int, int>>> scaled; // cell size -> logo pixmap, size
};
WallUi wall;

// STOY: a few tiles of static, shown in turn at random offsets.
std::vector<Pixmap> stoyTiles;
GC stoyGc = nullptr;
unsigned stoyFrame = 0;

ww::LogFile logFile; // --log FILE

void drawWall();
bool drawTickers();
bool tickersMoving = false; // a news cell scrolls or slides: redraw about 30 times a second

// Every process descended from a cell, keyed by pid. The start time guards
// against PID reuse. Orphans re-parent to us (child subreaper), so this map
// is what still ties them to their cell after their parent is gone.
struct Tracked { int cell; unsigned long long start; };
std::map<pid_t, Tracked> tracked;

Atom aNetClientList, aWmProtocols, aWmDeleteWindow, aWmTakeFocus, aNetWmStateFocused, aNetWmSyncRequestCounter,
    aNetWmFrameDrawn, aNetWmStateMaxVert, aNetWmStateMaxHorz;
Atom aNetWmPid, aNetWmState, aNetWmStateFullscreen, aNetSupported, aNetSupportingWmCheck, aNetWmName, aUtf8String;

// printf-style on purpose: the format attribute has the compiler check every
// call against its arguments.
void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log(const char *fmt, ...) // NOLINT(cert-dcl50-cpp)
{
    char text[2048];
    va_list args;
    va_start(args, fmt);
    (void)std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    (void)std::fprintf(stderr, "[wonderwall] %s\n", text);
    logFile.write(text);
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

struct ProcStat { pid_t ppid = 0; pid_t session = 0; unsigned long long start = 0; };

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
        if (index == 6)
            out->session = static_cast<pid_t>(std::stol(field));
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

// The cell a process belongs to when its parents are gone: every cell app
// starts its own session (setsid), and a helper that a D-Bus or launcher
// process started and then left (gnome-terminal-server, a browser's
// background process) keeps that session.
int cellBySession(pid_t pid)
{
    ProcStat stat;
    if (pid <= 1 || !readProcStat(pid, &stat))
        return -1;
    for (size_t i = 0; i < cells.size(); ++i)
        if (cells[i].pid > 0 && cells[i].pid == stat.session)
            return static_cast<int>(i);
    return -1;
}

// Map a window to the cell whose process tree owns it. Browsers and launchers
// open windows from child processes, so walk up the parent chain.
int cellForWindow(Window window)
{
    const pid_t windowOwner = windowPid(window);
    pid_t pid = windowOwner;
    for (int depth = 0; pid > 1 && depth < 32; ++depth) {
        for (size_t i = 0; i < cells.size(); ++i) {
            if (cells[i].pid > 0 && cells[i].pid == pid)
                return static_cast<int>(i);
        }
        pid = parentOf(pid);
    }
    if (const int bySession = cellBySession(windowOwner); bySession >= 0)
        return bySession;
    // Fallback for clients that do not set _NET_WM_PID: the first running
    // cell that still waits for its window. Never in embed mode: there the
    // desktop is full of the user's own windows.
    for (size_t i = 0; embedMode ? false : i < cells.size(); ++i) {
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
    const Rect r = client.tiled || client.fullscreen ? area : floatingRect(client.window, area);
    XSetWindowBorderWidth(dpy, client.window, 0);
    XMoveResizeWindow(dpy, client.window, r.x, r.y, static_cast<unsigned>(r.w),
                      static_cast<unsigned>(r.h));
    sendConfigureNotify(client.window, r);
}

Pixmap pixmapFromBgra(const std::vector<std::uint8_t> &bgra, int w, int h, GC gc);
ww::image::StoyStyle stoyStyle = ww::image::StoyStyle::Static; // "stoy on v1" changes it

std::string logoPathFor(const std::string &profilePath);

// A scramble mask: the whole screen (F9, stoyMask) or one cell scrambled in
// the profile. Each shows its own look made for its own size: TV static
// (tiles), a picture from scramble-vN.png (or a built-in broken screen), or
// the text crawl. Cell masks are there all the time, above the apps and below
// Admin View; the whole-screen mask covers everything.
unsigned long pixelFor(ww::ui::Color c);
struct Mask {
    Window window = None;
    ww::Rect rect;                                         // on the screen
    ww::image::StoyStyle look = ww::image::StoyStyle::Static;
    Pixmap picture = None;                                 // a picture, or the crawl's current frame
};
Mask screenMask;
std::vector<Mask> cellMasks;
ww::image::Gray crawlText; // v4: painted once from scramble-v4.txt, see loadCrawlText
Clock::time_point crawlStart = Clock::now();
void loadCrawlText();

std::vector<std::uint8_t> crawlBuffer; // the crawl's frame before it becomes a pixmap; kept while one runs

void crawlFrameFor(Mask &m)
{
    std::vector<std::uint8_t> &frame = crawlBuffer;
    const int w = std::max(1, m.rect.width), h = std::max(1, m.rect.height);
    ww::image::crawlFrame(crawlText, w, h, std::chrono::duration<double>(Clock::now() - crawlStart).count(), &frame);
    GC gc = XCreateGC(dpy, m.window, 0, nullptr);
    const Pixmap next = pixmapFromBgra(frame, w, h, gc);
    XFreeGC(dpy, gc);
    if (m.picture != None)
        XFreePixmap(dpy, m.picture);
    m.picture = next;
}

// Makes the mask's look (files are read now, so a replaced one shows).
// Where the static starts and how a picture is broken: only looks, but not
// the same from one start to the next.
std::uint32_t randomNumber()
{
    static std::mt19937 generator{std::random_device{}()};
    return static_cast<std::uint32_t>(generator());
}

void planMask(Mask &m)
{
    if (m.picture != None)
        XFreePixmap(dpy, m.picture);
    m.picture = None;
    if (m.look == ww::image::StoyStyle::Static)
        return;
    if (m.look == ww::image::StoyStyle::Crawl) {
        if (crawlText.pixels.empty())
            loadCrawlText();
        crawlFrameFor(m);
        return;
    }
    const std::string logo = logoPathFor(profilePathForSave);
    const std::string file = logo.substr(0, logo.size() - 8) + ww::image::stoyFileName(m.look); // 8: "logo.png"
    std::string png, error;
    ww::NativeFileSystem fs;
    if (!fs.read(file, &png, &error))
        log("scramble %s: cannot read %s (%s), showing a built-in broken screen", ww::image::stoyStyleName(m.look),
            file.c_str(), error.c_str());
    const int w = std::max(1, m.rect.width), h = std::max(1, m.rect.height);
    GC gc = XCreateGC(dpy, m.window, 0, nullptr); // plain fills: stoyGc tiles
    m.picture = pixmapFromBgra(ww::image::stoyPicture(m.look, w, h, randomNumber(), png), w, h, gc);
    XFreeGC(dpy, gc);
}

void drawMask(const Mask &m)
{
    const auto w = static_cast<unsigned>(std::max(0, m.rect.width)), h = static_cast<unsigned>(std::max(0, m.rect.height));
    if (m.picture != None) {
        GC gc = XCreateGC(dpy, m.window, 0, nullptr);
        XCopyArea(dpy, m.picture, m.window, gc, 0, 0, w, h, 0, 0);
        XFreeGC(dpy, gc);
    } else if (m.look == ww::image::StoyStyle::Static && !stoyTiles.empty() && stoyGc) {
        XFillRectangle(dpy, m.window, stoyGc, 0, 0, w, h);
    }
}

// Every visible mask; `next` moves the static on by one frame.
void drawStoy(bool next = false)
{
    if (next && !stoyTiles.empty() && stoyGc) {
        XSetTile(dpy, stoyGc, stoyTiles[stoyFrame++ % stoyTiles.size()]);
        XSetTSOrigin(dpy, stoyGc, static_cast<int>(randomNumber() % 256), static_cast<int>(randomNumber() % 256));
    }
    for (const Mask &m : cellMasks)
        drawMask(m);
    if (stoyOn)
        drawMask(screenMask);
}

bool isOurMask(Window window)
{
    return window == stoyMask ||
           std::any_of(cellMasks.begin(), cellMasks.end(), [&](const Mask &m) { return m.window == window; });
}

// The cell masks above every app, the whole-screen mask above everything.
void raiseStoy()
{
    for (const Mask &m : cellMasks)
        XRaiseWindow(dpy, m.window);
    if (stoyOn)
        XRaiseWindow(dpy, stoyMask);
}

void releaseStoyMemory();

// Cells scrambled in the profile (Admin View: "Scramble", then
// Save; or config scramble CELL LOOK): made at start, and again after Save.
void updateCellMasks()
{
    for (Mask &m : cellMasks) {
        if (m.picture != None)
            XFreePixmap(dpy, m.picture);
        XDestroyWindow(dpy, m.window);
    }
    cellMasks.clear();
    crawlText = {}; // a replaced scramble-v4.txt shows
    const auto rects = profile.layout.cellRects({0, 0, screenW, screenH});
    std::string list;
    for (std::size_t i = 0; i < rects.size(); ++i) {
        const ww::LayoutCell &cell = profile.layout.cells()[i];
        Mask m;
        if (cell.scramble.empty() || !ww::image::parseStoyStyle(cell.scramble, &m.look))
            continue;
        m.rect = rects[i];
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.background_pixel = pixelFor({128, 128, 128});
        attrs.event_mask = ExposureMask | ButtonPressMask; // clicks stop here, never reach the app
        m.window = XCreateWindow(dpy, root, m.rect.x, m.rect.y, static_cast<unsigned>(std::max(1, m.rect.width)),
                                 static_cast<unsigned>(std::max(1, m.rect.height)), 0, CopyFromParent, InputOutput,
                                 CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
        XStoreName(dpy, m.window, "WonderWall scramble cell");
        planMask(m);
        XMapRaised(dpy, m.window);
        cellMasks.push_back(m);
        list += (list.empty() ? "" : ", ") + std::to_string(cell.id) + " (" + cell.scramble + ")";
    }
    raiseStoy();
    drawStoy();
    XFlush(dpy);
    releaseStoyMemory(); // the masks that went away
    if (!list.empty())
        log("scrambled cells: %s", list.c_str());
}

// Once no mask needs them, the crawl's text and frame and the freed picture
// memory go back to the system (glibc keeps freed heap otherwise).
void releaseStoyMemory()
{
    const auto crawls = [](const Mask &m) { return m.look == ww::image::StoyStyle::Crawl; };
    if (!(stoyOn && crawls(screenMask)) && std::none_of(cellMasks.begin(), cellMasks.end(), crawls)) {
        crawlText = {};
        std::vector<std::uint8_t>().swap(crawlBuffer);
    }
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

// F9: the whole screen, whatever the cells are set to.
void setStoy(bool on)
{
    stoyOn = on;
    if (on) {
        screenMask.window = stoyMask;
        screenMask.rect = {0, 0, screenW, screenH};
        screenMask.look = stoyStyle;
        crawlText = {}; // a replaced scramble-v4.txt shows
        planMask(screenMask);
        XMapRaised(dpy, stoyMask);
        // While STOY is on, no key or click may reach the hidden apps. The
        // active grabs route everything to WonderWall; F9/F10 still work
        // because they are handled from any KeyPress.
        XSync(dpy, False);
        for (int attempt = 0; attempt < 10; ++attempt) {
            if (XGrabKeyboard(dpy, stoyMask, False, GrabModeAsync, GrabModeAsync, CurrentTime) ==
                GrabSuccess)
                break;
            usleep(20000); // another client may hold a grab for a moment
        }
        XGrabPointer(dpy, stoyMask, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        drawStoy(true);
        log("scramble on %s", ww::image::stoyStyleName(stoyStyle));
    } else {
        XUngrabKeyboard(dpy, CurrentTime);
        XUngrabPointer(dpy, CurrentTime);
        XUnmapWindow(dpy, stoyMask);
        if (screenMask.picture != None)
            XFreePixmap(dpy, screenMask.picture);
        screenMask.picture = None;
        releaseStoyMemory();
        log("scramble off");
    }
    XFlush(dpy);
}

Window focusedClient = None; // embed mode: the app window that should have the keyboard

// _NET_WM_STATE of an app window: fullscreen in its cell, and in embed mode
// "focused" for the one with the keyboard. Under a desktop that announces
// _NET_WM_STATE_FOCUSED (GNOME), GTK apps take keys only when it is set, and
// the desktop no longer sets it for a window WonderWall holds.
void writeNetWmState(Window window, bool fullscreen)
{
    unsigned long state[4];
    int n = 0;
    if (fullscreen)
        state[n++] = aNetWmStateFullscreen;
    if (embedMode && window == focusedClient)
        state[n++] = aNetWmStateFocused;
    // A window that fills its cell is "maximized" to the app: GTK then
    // draws no shadow or resize margin round it (a black band in the cell).
    if (const auto it = clients.find(window); embedMode && it != clients.end() && it->second.tiled) {
        state[n++] = aNetWmStateMaxVert;
        state[n++] = aNetWmStateMaxHorz;
    }
    XChangeProperty(dpy, window, aNetWmState, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(state), n);
}

void markFocused(Window window)
{
    const Window before = focusedClient;
    focusedClient = window;
    for (Window w : {before, window})
        if (w != None)
            if (const auto it = clients.find(w); it != clients.end())
                writeNetWmState(w, it->second.fullscreen);
}

// The keyboard to an app window. In embed mode the desktop's window manager
// decides which top-level window has the keyboard (GNOME gave it to the
// WonderWall window itself, so nothing could be typed in its apps): the
// WonderWall window takes no focus of its own (WM_TAKE_FOCUS, input false)
// and passes it on to the app window last clicked.
bool takesFocus(Window window)
{
    Atom *protocols = nullptr;
    int count = 0;
    bool takes = false;
    if (XGetWMProtocols(dpy, window, &protocols, &count)) {
        takes = std::find(protocols, protocols + count, aWmTakeFocus) != protocols + count;
        XFree(protocols);
    }
    return takes;
}

void focus(Window window, Time when = CurrentTime)
{
    if (embedMode)
        markFocused(window);
    XSetInputFocus(dpy, window, embedMode ? RevertToParent : RevertToPointerRoot, when);
    // ICCCM: an app that asks for WM_TAKE_FOCUS is told so too. GTK 3 then
    // gives the keyboard to its own focus window; without it a GNOME
    // Terminal held by WonderWall showed focus but took no keys.
    if (takesFocus(window)) {
        XClientMessageEvent take{};
        take.type = ClientMessage;
        take.window = window;
        take.message_type = aWmProtocols;
        take.format = 32;
        take.data.l[0] = static_cast<long>(aWmTakeFocus);
        take.data.l[1] = static_cast<long>(when);
        XSendEvent(dpy, window, False, NoEventMask, reinterpret_cast<XEvent *>(&take));
    }
}

bool hasFullscreenState(Window window);
void manage(Window window)
{
    beat("placing a new window in its cell");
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
    client.fullscreen = hasFullscreenState(window); // started fullscreen: it fills its cell

    clients[window] = client;
    XSelectInput(dpy, window, StructureNotifyMask | PropertyChangeMask);
    XGrabButton(dpy, AnyButton, AnyModifier, window, False, ButtonPressMask, GrabModeSync,
                GrabModeAsync, None, None);
    applyGeometry(client);
    XMapWindow(dpy, window);
    if (!client.tiled)
        XRaiseWindow(dpy, window);
    raiseStoy();
    // A window that comes later (an app restarting, a slow app starting)
    // does not take the keyboard from the app last clicked; a dialog of that
    // app does.
    if (focusedClient == None || !clients.count(focusedClient) || owner == focusedClient)
        focus(window);
    else if (embedMode)
        writeNetWmState(window, client.fullscreen); // tiled: maximized, see writeNetWmState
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

bool stopBuiltin(Cell &cell);

class X11Backend final : public ww::ProcessBackend
{
public:
    bool start(int cellId, const std::vector<std::string> &command, std::string *error) override
    {
        Cell *cell = findCell(cellId);
        if (!cell || command.empty())
            return false;
        if (ww::ui::isIncidentsCommand(command)) { // drawn on the wall, no process
            cell->incidents = true;
            cell->builtinStopped = false;
            wall.dirty = true;
            log("cell %d: showing the days without incidents (none)", cellId);
            return true;
        }
        if (ww::ui::isClockCommand(command)) { // drawn on the wall, no process
            cell->clock = true;
            cell->clockTenths = ww::ui::clockShowsTenths(command);
            cell->builtinStopped = false;
            wall.dirty = true;
            log("cell %d: showing the clock", cellId);
            return true;
        }
        if (ww::ui::isCountdownCommand(command)) { // drawn on the wall, no process
            std::time_t target = 0;
            if (!ww::ui::parseCountdownTarget(command[1], std::time(nullptr), &target, error))
                return false;
            cell->countdown = true;
            cell->countdownTarget = static_cast<double>(target);
            cell->countdownWindow = std::clamp(cell->countdownTarget - ww::ui::epochSeconds(), 0.0, 3600.0);
            cell->builtinStopped = false;
            wall.dirty = true;
            log("cell %d: counting down to %s", cellId, ww::ui::countdownTargetLabel(target).c_str());
            return true;
        }
        if (ww::ui::isGlobeCommand(command)) { // drawn on the wall; pins.json read by the timers
            const std::string dir = logoPathFor(profilePathForSave);
            cell->globe = std::make_shared<ww::ui::GlobeSource>(command, dir.substr(0, dir.size() - 8)); // 8: "logo.png"
            cell->builtinStopped = false;
            wall.dirty = true;
            log("cell %d: showing the globe (pins: %s)", cellId, cell->globe->pinsPath().c_str());
            return true;
        }
        if (ww::ui::isTickerCommand(command)) { // drawn on the wall; the feeds are fetched by curl
            cell->ticker = std::make_shared<ww::ui::TickerSource>(ww::ui::tickerUrls(command));
            cell->builtinStopped = false;
            wall.dirty = true;
            log("cell %d: showing the news from %zu feed(s)", cellId, command.size() - 1);
            return true;
        }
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
            if (code == ENOENT) // the same program under the name another distribution gives it
                if (const char *const *names = sameProgramNames(argv[0]))
                    for (const char *wanted = argv[0]; *names; ++names)
                        if (std::strcmp(*names, wanted) != 0) {
                            argv[0] = const_cast<char *>(*names);
                            execvp(argv[0], argv.data());
                        }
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
            if (stopBuiltin(*cell))
                return;
            scanProcesses();
            signalCellTree(indexOf(*cell), SIGTERM);
            log("cell %d: stopping process tree of %d", cellId, cell->pid);
        }
    }

    void forceStop(int cellId) override
    {
        if (Cell *cell = findCell(cellId)) {
            if (stopBuiltin(*cell))
                return;
            scanProcesses();
            signalCellTree(indexOf(*cell), SIGKILL);
            log("cell %d: forced kill", cellId);
        }
    }
};

X11Backend backend;
std::unique_ptr<ww::Supervisor> supervisor;

bool stopBuiltin(Cell &cell)
{
    if (!cell.clock && !cell.countdown && !cell.incidents && !cell.ticker && !cell.globe)
        return false;
    cell.clock = false;
    cell.countdown = false;
    cell.incidents = false;
    cell.ticker.reset(); // a fetch still under way finds no ticker and is dropped
    cell.globe.reset();
    cell.builtinStopped = true;
    wall.dirty = true;
    return true;
}

// News feeds. http(s) is fetched by curl in a child process (no TLS or HTTP
// code in WonderWall), its output read through a pipe without blocking;
// file:// is read directly. Results go to the cell's TickerSource if the cell
// still shows that ticker.
struct Fetch {
    std::weak_ptr<ww::feed::Fetcher> source; // a cell's ticker, Admin View's stream test
    std::string url;
    pid_t pid = 0;
    int fd = -1;          // curl's stdout, -1 once read to the end
    std::string body;
    bool exited = false;
    int status = 0;
};
std::vector<Fetch> fetches;
constexpr std::size_t kMaxFeedBytes = 8u << 20;

// The ticker's clock: seconds since WonderWall started (steady).
double wallSeconds()
{
    static const auto start = Clock::now();
    return std::chrono::duration<double>(Clock::now() - start).count();
}

std::string curlProblem(int status)
{
    if (!WIFEXITED(status))
        return "curl was stopped";
    switch (WEXITSTATUS(status)) {
    case 6: return "cannot find the server";
    case 7: return "cannot connect to the server";
    case 22: return "the server answered with an error";
    case 28: return "timed out";
    case 35: case 60: return "secure connection failed";
    case 127: return "curl is not installed";
    default: return "curl failed (" + std::to_string(WEXITSTATUS(status)) + ")";
    }
}

void drawAdmin(); // below

void finishFetch(Fetch &f)
{
    auto source = f.source.lock();
    if (!source)
        return;
    const bool ok = WIFEXITED(f.status) && WEXITSTATUS(f.status) == 0;
    source->deliver(f.url, ok, f.body, ok ? "" : curlProblem(f.status), wallSeconds());
    log("%s %s: %s", source->what(), f.url.c_str(), ok ? "fetched" : curlProblem(f.status).c_str());
    wall.dirty = true;
    if (admin.open && admin.view) // the stream test may have its answer
        drawAdmin();
}

// Fetch what `fetcher` (a news cell's feeds, Admin View's stream test) asks for now.
void fetchFor(const std::shared_ptr<ww::feed::Fetcher> &fetcher)
{
    if (!fetcher)
        return;
    const double now = wallSeconds();
    for (const std::string &url : fetcher->due(now)) {
        if (const std::string path = ww::feed::filePathOf(url); !path.empty()) {
            ww::NativeFileSystem fs;
            std::string body, error;
            const bool ok = fs.read(path, &body, &error);
            fetcher->deliver(url, ok, body, error, now);
            wall.dirty = true;
            continue;
        }
        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
            fetcher->deliver(url, false, "", "not a web address", now);
            continue;
        }
        int out[2];
        if (pipe2(out, O_CLOEXEC) != 0) {
            fetcher->deliver(url, false, "", std::string("pipe: ") + std::strerror(errno), now);
            continue;
        }
        const pid_t pid = fork();
        if (pid == 0) {
            dup2(out[1], STDOUT_FILENO);
            const int null = open("/dev/null", O_WRONLY);
            if (null >= 0)
                dup2(null, STDERR_FILENO);
            sigset_t none;
            sigemptyset(&none);
            sigprocmask(SIG_SETMASK, &none, nullptr);
            // Only http(s), also after a redirect, and never from https
            // down to http; curl reads no ~/.curlrc (-q, first).
            const bool secure = url.rfind("https://", 0) == 0;
            execlp("curl", "curl", "-q", "-fsSL", "--proto", "=http,https", "--proto-redir",
                   secure ? "=https" : "=http,https", "--max-redirs", "5", "--max-time", "20",
                   "--max-filesize", "8388608", "--", url.c_str(), static_cast<char *>(nullptr));
            _exit(127);
        }
        close(out[1]);
        if (pid < 0) {
            close(out[0]);
            fetcher->deliver(url, false, "", std::string("fork: ") + std::strerror(errno), now);
            continue;
        }
        fcntl(out[0], F_SETFL, fcntl(out[0], F_GETFL) | O_NONBLOCK);
        Fetch f;
        f.source = fetcher;
        f.url = url;
        f.pid = pid;
        f.fd = out[0];
        fetches.push_back(std::move(f));
    }
}

void startFetches()
{
    for (Cell &cell : cells)
        fetchFor(cell.ticker);
    if (admin.open && admin.view) // Edit sources' stream test
        fetchFor(admin.view->fetcher(wallSeconds()));
}

// Reads what curl wrote so far; a fetch is done when its output has ended
// and curl has exited.
void readFetches()
{
    char chunk[65536];
    for (Fetch &f : fetches) {
        while (f.fd >= 0) {
            const ssize_t n = read(f.fd, chunk, sizeof chunk);
            if (n > 0 && f.body.size() < kMaxFeedBytes) {
                f.body.append(chunk, static_cast<std::size_t>(n));
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EINTR))
                break;
            if (n > 0)
                continue; // over the limit: read on to the end, keep nothing more
            close(f.fd);
            f.fd = -1;
        }
    }
    for (auto it = fetches.begin(); it != fetches.end();) {
        if (it->fd < 0 && it->exited) {
            finishFetch(*it);
            it = fetches.erase(it);
        } else {
            ++it;
        }
    }
}

bool fetchExited(pid_t pid, int status)
{
    for (Fetch &f : fetches) {
        if (f.pid == pid) {
            f.exited = true;
            f.status = status;
            return true;
        }
    }
    return false;
}

void reapChildren()
{
    for (auto &cell : cells) {
        if (cell.builtinStopped) {
            cell.builtinStopped = false;
            log("cell %d: built-in app stopped", cell.id);
            supervisor->onExited(cell.id, Clock::now());
        }
    }
    int status = 0;
    pid_t pid;
    // As child subreaper we also reap orphaned grandchildren here.
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        if (fetchExited(pid, status))
            continue;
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

// Notices `wonderwall config ...` over SSH (or an editor) changing the files.
ww::ChangeWatch fileWatch;
ww::ChangeWatch logoWatch; // a new logo.png is shown without restarting the apps
void reloadLogo();

bool handleCommand(const std::string &line);

// The inbox: `wonderwall --profile P --send "stoy on"` (also over SSH, with
// no access to the X server) leaves lines in P.commands. Taking the file by
// renaming it means a line written meanwhile goes to a new file.
void readInbox()
{
    const std::string inbox = profilePathForSave + ".commands", taken = inbox + ".taken";
    if (std::rename(inbox.c_str(), taken.c_str()) != 0)
        return; // nothing queued
    std::string text, error;
    // Only a file of this user's own: whoever else could leave lines here
    // could turn scramble off or stop the wall.
    if (!ww::readOwnFile(taken, &text, &error)) {
        log("control: ignored %s: %s", inbox.c_str(), error.c_str());
        text.clear();
    }
    (void)std::remove(taken.c_str());
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        log("control (from %s): %s", inbox.c_str(), line.c_str());
        if (!handleCommand(line)) {
            keepRunning = false;
            return;
        }
    }
}

void nudgeAfterFullscreen();
void adoptFromDesktop();
void finishWithdrawals(bool timeoutOnly);
void runTimers()
{
    beat("timers");
    const auto now = Clock::now();
    static Clock::time_point nextScan{}, nextWatch{}, nextStoy{}, nextFrame{}, nextStatic{};
    if (now >= nextStoy) { // the moving looks: static about 15 frames a second, the crawl 25
        // Static moves on by the clock, whatever wakes the loop.
        const bool staticFrame = now >= nextStatic;
        if (staticFrame)
            nextStatic = now + std::chrono::milliseconds(66);
        bool any = false;
        const auto step = [&](Mask &m) {
            if (m.look == ww::image::StoyStyle::Crawl) {
                crawlFrameFor(m);
                drawMask(m);
                any = true;
            } else if (m.look == ww::image::StoyStyle::Static && staticFrame) {
                any = true;
            }
        };
        for (Mask &m : cellMasks)
            step(m);
        if (stoyOn)
            step(screenMask);
        if (any && staticFrame)
            drawStoy(true);
        nextStoy = now + std::chrono::milliseconds(35); // the loop wakes every 40 ms; a little early must not skip a frame
    }
    if (wall.dirty || (std::time(nullptr) != wall.shown && std::any_of(cells.begin(), cells.end(), [](const Cell &c) { return c.clock; })))
        drawWall();
    if (now >= nextFrame) {
        tickersMoving = drawTickers();
        nextFrame = now + std::chrono::milliseconds(33);
    }
    if (now >= nextScan) {
        scanProcesses();
        if (!withdrawing.empty())
            finishWithdrawals(false);
        static Clock::time_point nextAdopt{};
        if (now >= nextAdopt) { // a window the desktop did not announce: rarely, it is cheap only with the cache
            adoptFromDesktop();
            nextAdopt = now + std::chrono::seconds(2);
        }
        nextScan = now + std::chrono::milliseconds(250);
    }
    if (now >= nextWatch) {
        nextWatch = now + std::chrono::seconds(1);
        readInbox();
        startFetches();
        ww::NativeFileSystem fs;
        for (Cell &cell : cells) // globe cells: pins.json read again when it changed
            if (cell.globe)
                if (const std::string line = cell.globe->refresh(fs, wallSeconds()); !line.empty()) {
                    log("cell %d: %s", cell.id, line.c_str());
                    wall.dirty = true;
                }
        if (logoWatch.changed(fs))
            reloadLogo();
        if (fileWatch.changed(fs)) {
            const ww::LoadedProfile changed = ww::loadProfile(fs, profilePathForSave);
            if (changed.source != ww::ProfileSource::Profile) {
                log("%s changed but cannot be used (%s); keeping the current profile", profilePathForSave.c_str(),
                    changed.problems.empty() ? "?" : changed.problems.front().c_str());
            } else {
                for (const auto &line : ww::describeProfileChanges(profile, changed.profile))
                    log("profile changed on disk: %s", line.c_str());
                const ww::LoadedSettings catalog = ww::loadSettings(fs, settingsPathInUse);
                if (!catalog.problem.empty())
                    log("%s changed but is broken: %s", settingsPathInUse.c_str(), catalog.problem.c_str());
                for (const auto &line : ww::describeSettingsChanges(loadedSettings, catalog.settings))
                    log("catalog changed on disk: %s", line.c_str());
                // The same as after Save in Admin View: stop every cell and
                // start WonderWall again with the new files.
                log("profile or catalog changed on disk; restarting with it");
                restartAfterShutdown = true;
                keepRunning = false;
            }
        }
    }
    nudgeAfterFullscreen();
    supervisor->tick(now);
}

void writeStatus()
{
    if (controlPath.empty())
        return;
    const std::string path = controlPath + ".status";
    const std::string tmp = path + ".tmp";
    const auto number = [](long v) { return std::to_string(v); };
    const auto rect = [&](const ww::Rect &r) {
        return number(r.x) + " " + number(r.y) + " " + number(r.width) + " " + number(r.height);
    };
    const std::string problem = quoteFree(profileProblem);
    std::string text = std::string("profile ") + ww::sourceName(profileSource) +
                       (problem.empty() ? "" : " error=\"" + problem + "\"") + "\n";
    text += settingsLine + "\n";
    text += std::string("scramble ") + (stoyOn ? std::string("on ") + ww::image::stoyStyleName(stoyStyle) : "off") + "\n";
    std::string scrambled;
    for (const auto &cell : profile.layout.cells())
        if (!cell.scramble.empty())
            scrambled += " " + std::to_string(cell.id) + ":" + cell.scramble;
    text += "scrambled cells" + (scrambled.empty() ? std::string(" none") : scrambled) + "\n";
    text += std::string("admin ") + (admin.open ? "open" : "closed") + "\n";
    if (admin.open && admin.view) {
        // Geometry of the Admin View controls, for automated tests and support.
        for (const auto &b : admin.view->buttons())
            text += "button " + b.id + " " + rect(b.rect) + " enabled=" + (b.enabled ? "1" : "0") + "\n";
        for (const auto &c : admin.view->profile().layout.cells())
            text += "cellrect " + number(c.id) + " " + rect(admin.view->previewCellRect(c.id)) + "\n";
        if (admin.view->editingSource()) {
            static const char *const names[] = {"name", "address", "group"};
            for (int f = 0; f < 3; ++f)
                text += std::string("field ") + names[f] + " " +
                        rect(admin.view->fieldRect(static_cast<ww::AdminView::Field>(f))) + "\n";
        }
        text += "message " + quoteFree(admin.view->message()) + "\n";
    }
    for (const auto &cell : cells) {
        char window[32];
        const auto hex = std::to_chars(window, window + sizeof window, cell.tiled, 16);
        const std::string extra = " pid=" + number(cell.pid) + " window=0x" + std::string(window, hex.ptr);
        text += supervisor->statusLine(cell.id, extra) + "\n";
    }
    for (const auto &cell : cells) {
        if (cell.ticker)
            text += "ticker " + number(cell.id) + " items=" + std::to_string(cell.ticker->items().size()) +
                    " status=\"" + quoteFree(cell.ticker->status()) + "\"\n";
    }
    // Written whole, then put in place in one step: a reader never sees half
    // a status, and a failed write (a full disk) leaves the last one.
    FILE *file = ww::openPrivateFile(tmp, false); // often in /tmp: no links, only for this user
    if (!file)
        return;
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (std::fclose(file) != 0 || !written || std::rename(tmp.c_str(), path.c_str()) != 0)
        (void)std::remove(tmp.c_str());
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
        if (!command.style.empty())
            ww::image::parseStoyStyle(command.style, &stoyStyle);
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

// Does the window's _NET_WM_STATE say fullscreen (e.g. a browser started
// with --start-fullscreen or --kiosk)?
bool hasFullscreenState(Window window)
{
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = nullptr;
    bool fullscreen = false;
    if (XGetWindowProperty(dpy, window, aNetWmState, 0, 32, False, XA_ATOM, &type, &format, &count, &after, &data) ==
            Success && data) {
        if (type == XA_ATOM && format == 32) {
            const auto *atoms = reinterpret_cast<const unsigned long *>(data);
            fullscreen = std::find(atoms, atoms + count, aNetWmStateFullscreen) != atoms + count;
        }
        XFree(data);
    }
    return fullscreen;
}

// Windows that left fullscreen: when to make them one pixel smaller, then
// when to give them their cell again.
struct Nudge {
    Clock::time_point at;
    bool shrunk = false;
    int width = 0, height = 0; // the size before the nudge
};
std::map<Window, Nudge> fullscreenNudges;

void nudgeAfterFullscreen()
{
    const auto now = Clock::now();
    for (auto it = fullscreenNudges.begin(); it != fullscreenNudges.end();) {
        Nudge &nudge = it->second;
        const auto client = clients.find(it->first);
        if (client == clients.end() || client->second.fullscreen || client->second.cell < 0) {
            it = fullscreenNudges.erase(it);
            continue;
        }
        if (now < nudge.at) {
            ++it;
            continue;
        }
        if (!nudge.shrunk) {
            XWindowAttributes attrs{};
            if (XGetWindowAttributes(dpy, client->second.window, &attrs) && attrs.width > 1 && attrs.height > 1) {
                nudge.width = attrs.width;
                nudge.height = attrs.height;
                XResizeWindow(dpy, client->second.window, static_cast<unsigned>(attrs.width - 1),
                              static_cast<unsigned>(attrs.height - 1));
            }
            nudge.shrunk = true;
            nudge.at = now + std::chrono::milliseconds(150);
            ++it;
            continue;
        }
        if (nudge.width > 0)
            XResizeWindow(dpy, client->second.window, static_cast<unsigned>(nudge.width), static_cast<unsigned>(nudge.height));
        applyGeometry(client->second);
        it = fullscreenNudges.erase(it);
    }
}

// A fullscreen request (a video's fullscreen button) is granted, but inside
// the cell: the window is told it is fullscreen, so the page shows the video
// over the whole window, and the window fills its cell, never the screen. A
// refused request would make the browser drop out of fullscreen again.
void setFullscreen(Client &client, bool on)
{
    client.fullscreen = on;
    writeNetWmState(client.window, on);
    if (!on) {
        // Chrome tells the page that fullscreen is over only when its window
        // changes size, which it never does here (the cell, before and after):
        // a moment later, one pixel smaller for a moment, then the cell again.
        fullscreenNudges[client.window] = {Clock::now() + std::chrono::milliseconds(150), false};
    }
    applyGeometry(client);
    if (on && !client.tiled)
        XRaiseWindow(dpy, client.window);
    raiseStoy();
    log("window 0x%lx in cell %d: fullscreen %s (fills the cell)", client.window,
        client.cell >= 0 ? cells[client.cell].id : -1, on ? "on" : "off");
}

// _NET_SUPPORTED tells apps that WonderWall understands fullscreen; without
// it some browsers do not ask, or give up at once.
void announceEwmh()
{
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    const Window check = XCreateWindow(dpy, root, -1, -1, 1, 1, 0, CopyFromParent, InputOnly, CopyFromParent,
                                       CWOverrideRedirect, &attrs);
    XChangeProperty(dpy, check, aNetSupportingWmCheck, XA_WINDOW, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(&check), 1);
    XChangeProperty(dpy, check, aNetWmName, aUtf8String, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char *>("WonderWall"), 10);
    XChangeProperty(dpy, root, aNetSupportingWmCheck, XA_WINDOW, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(&check), 1);
    const unsigned long supported[] = {aNetSupported, aNetSupportingWmCheck, aNetWmName, aNetWmState,
                                       aNetWmStateFullscreen};
    XChangeProperty(dpy, root, aNetSupported, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(supported), 5);
}

// ---- Admin View ----------------------------------------------------------
// The logic is ww::AdminView (core). Here: an override-redirect window on top
// of everything, painted from its DisplayList with core X fonts, and input.


unsigned long pixelFor(ww::ui::Color c)
{
    Visual *visual = DefaultVisual(dpy, DefaultScreen(dpy));
    if (visual->c_class == TrueColor) {
        const auto channel = [](unsigned long mask, unsigned value) {
            if (!mask)
                return 0UL;
            const int shift = __builtin_ctzl(mask);
            const unsigned long max = mask >> shift;
            return ((value * max + 127) / 255) << shift;
        };
        return channel(visual->red_mask, c.r) | channel(visual->green_mask, c.g) |
               channel(visual->blue_mask, c.b);
    }
    XColor color{};
    color.red = static_cast<unsigned short>(c.r * 257);
    color.green = static_cast<unsigned short>(c.g * 257);
    color.blue = static_cast<unsigned short>(c.b * 257);
    XAllocColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)), &color);
    return color.pixel;
}

void initAdmin()
{
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = pixelFor(ww::ui::colors::background);
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                       KeyPressMask;
    admin.window = XCreateWindow(dpy, root, 0, 0, static_cast<unsigned>(screenW),
                                 static_cast<unsigned>(screenH), 0, CopyFromParent, InputOutput,
                                 CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask,
                                 &attrs);
    XStoreName(dpy, admin.window, "WonderWall Admin View");
    admin.buffer = XCreatePixmap(dpy, admin.window, static_cast<unsigned>(screenW),
                                 static_cast<unsigned>(screenH),
                                 static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy))));
    admin.gc = XCreateGC(dpy, admin.window, 0, nullptr);
    // Core X fonts ship with the X server (xfonts-base): no font library.
    // Prefer the Unicode build of the fixed font; fall back to Latin-1.
    static const struct { const char *name; bool unicode; } fonts[] = {
        {"-misc-fixed-medium-r-normal--15-*-*-*-c-90-iso10646-1", true},
        {"-misc-fixed-medium-r-normal--13-*-*-*-c-80-iso10646-1", true},
        {"-misc-fixed-medium-r-normal--15-*-*-*-c-90-iso8859-1", false},
        {"-misc-fixed-medium-r-semicondensed--13-*-*-*-c-60-iso8859-1", false},
        {"9x15", false},
        {"fixed", false},
    };
    for (const auto &candidate : fonts) {
        admin.font = XLoadQueryFont(dpy, candidate.name);
        if (admin.font) {
            admin.unicodeFont = candidate.unicode;
            log("Admin View font: %s", candidate.name);
            break;
        }
    }
    if (admin.font) {
        XSetFont(dpy, admin.gc, admin.font->fid);
        admin.metrics.charWidth = admin.font->max_bounds.width;
        admin.metrics.lineHeight = admin.font->ascent + admin.font->descent;
        admin.ascent = admin.font->ascent;
    }
    admin.metrics.lineHeight += 2;
}

std::vector<char32_t> decodeUtf8(const std::string &text)
{
    std::vector<char32_t> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto b = static_cast<unsigned char>(text[i]);
        int extra = b < 0x80 ? 0 : (b & 0xE0) == 0xC0 ? 1 : (b & 0xF0) == 0xE0 ? 2 : (b & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0 || i + static_cast<std::size_t>(extra) >= text.size() + (extra == 0 ? 1 : 0)) {
            out.push_back(U'?');
            ++i;
            continue;
        }
        char32_t cp = extra == 0 ? b : b & (0x3F >> extra);
        for (int k = 1; k <= extra; ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]) & 0x3F);
        out.push_back(cp);
        i += static_cast<std::size_t>(extra) + 1;
    }
    return out;
}

// Bigger text (the news app): the nearest core X font to a pixel size.
// Scalable monospace fonts give the exact size when the server has them
// (fonts-dejavu-core, xfonts-scalable); otherwise the largest fixed bitmap
// font that fits.
struct SizedFont {
    XFontStruct *font = nullptr;
    bool unicode = false;
};

SizedFont fontFor(int size)
{
    if (size <= 0 || !admin.font)
        return {admin.font, admin.unicodeFont};
    static std::map<int, SizedFont> cache;
    if (auto it = cache.find(size); it != cache.end())
        return it->second;
    static const struct { const char *pattern; bool unicode; bool exact; } candidates[] = {
        {"-misc-fixed-medium-r-normal--%d-*-*-*-c-*-iso10646-1", true, true},
        {"-*-dejavu sans mono-medium-r-normal--%d-*-*-*-m-*-iso10646-1", true, true},
        {"-*-liberation mono-regular-r-normal--%d-*-*-*-m-*-iso10646-1", true, true},
        {"-*-courier*-medium-r-normal--%d-*-*-*-m-*-iso8859-1", false, true},
        {"-sony-fixed-medium-r-normal--%d-*-*-*-c-*-iso8859-1", false, false},
        {"-misc-fixed-medium-r-normal--%d-*-*-*-c-*-iso10646-1", true, false},
    };
    SizedFont best{admin.font, admin.unicodeFont};
    bool found = false;
    for (const auto &c : candidates) {
        static const int bitmapSizes[] = {24, 20, 18, 15, 14, 13};
        for (int px : c.exact ? std::vector<int>{size} : std::vector<int>(std::begin(bitmapSizes), std::end(bitmapSizes))) {
            if (px > size)
                continue;
            char name[160];
            // c.pattern is one of the fixed patterns above, each with one %d.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
            (void)std::snprintf(name, sizeof name, c.pattern, px);
#pragma GCC diagnostic pop
            if (XFontStruct *font = XLoadQueryFont(dpy, name)) {
                best = {font, c.unicode};
                found = true;
                log("font for %dpx text: %s", size, name);
                break;
            }
        }
        if (found)
            break;
    }
    cache[size] = best;
    return best;
}

// Big text (clock, news) is drawn smoothly from a TrueType font already on
// the system, with WonderWall's own rasterizer: X11's core fonts are bitmaps
// that turn jagged when large. Without such a font the core fonts are used.
ww::ui::TrueTypeFont textFont;
std::map<std::pair<char32_t, int>, ww::ui::GlyphBitmap> glyphCache;

// Where a font file is depends on the distribution: Debian and Ubuntu use
// /usr/share/fonts/truetype/<family>/, Fedora /usr/share/fonts/<package>/
// (dejavu-sans-mono-fonts, liberation-mono-fonts, adwaita-mono-fonts), Arch
// /usr/share/fonts/TTF/. So the font folders are searched for the file names,
// in this order of preference, a few levels deep.
std::string findSystemFont()
{
    static const char *const names[] = {
        "DejaVuSansMono.ttf",     "UbuntuMono-R.ttf",      "LiberationMono-Regular.ttf",
        "NotoSansMono-Regular.ttf", "AdwaitaMono-Regular.ttf", "FreeMono.ttf",
    };
    constexpr std::size_t count = std::size(names);
    std::vector<std::string> found(count);
    std::size_t best = count;
    std::vector<std::pair<std::string, int>> folders{{"/usr/share/fonts", 0}, {"/usr/local/share/fonts", 0}};
    while (!folders.empty() && best > 0) {
        const auto [folder, depth] = folders.back();
        folders.pop_back();
        DIR *dir = opendir(folder.c_str());
        if (!dir)
            continue;
        while (const dirent *entry = readdir(dir)) {
            const std::string name = entry->d_name;
            if (name.empty() || name[0] == '.')
                continue;
            const std::string path = folder + "/" + name;
            struct stat info{};
            if (stat(path.c_str(), &info) != 0)
                continue;
            if (S_ISDIR(info.st_mode)) {
                if (depth < 3)
                    folders.emplace_back(path, depth + 1);
                continue;
            }
            for (std::size_t i = 0; i < best; ++i) {
                if (name == names[i] && found[i].empty()) {
                    found[i] = path;
                    best = i;
                    break;
                }
            }
        }
        closedir(dir);
    }
    return best < count ? found[best] : std::string();
}

void loadTextFont()
{
    std::vector<std::string> candidates;
    if (const char *own = std::getenv("WONDERWALL_FONT"); own && *own)
        candidates.emplace_back(own);
    // The usual place on Ubuntu first: no folder search when it is there.
    candidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf");
    if (std::string found = findSystemFont(); !found.empty())
        candidates.push_back(std::move(found));
    for (const auto &path : candidates) {
        if (textFont.loadFile(path)) {
            log("text font: %s", path.c_str());
            return;
        }
    }
    log("no TrueType font found: big text uses the X core fonts");
}

// Admin View's text is drawn with the X server's core fonts when it has the
// Unicode fixed font (xfonts-base on Ubuntu). An X server without it, such as
// Xwayland on a Fedora desktop, has only its built-in Latin-1 "fixed": then
// Admin View is drawn with the TrueType font too, at the same size, so
// nothing has to be installed.
int adminTextSize = 0; // pixels; 0: the core font

void chooseAdminText()
{
    if (admin.unicodeFont || !textFont.valid() || DefaultVisual(dpy, DefaultScreen(dpy))->c_class != TrueColor)
        return;
    adminTextSize = 15;
    admin.metrics.charWidth = textFont.advance(U'0', adminTextSize);
    admin.metrics.lineHeight = adminTextSize + 2;
    log("Admin View text: the TrueType font (the X server has no Unicode fixed font)");
}

const ww::ui::GlyphBitmap &glyphFor(char32_t cp, int lineHeight)
{
    if (glyphCache.size() > 4000)
        glyphCache.clear();
    const auto key = std::make_pair(cp, lineHeight);
    auto it = glyphCache.find(key);
    if (it == glyphCache.end())
        it = glyphCache.emplace(key, textFont.render(cp, lineHeight)).first;
    return it->second;
}

// One colour channel of a TrueColor pixel: where it sits and how wide it is.
struct Channel
{
    int shift = 0;
    unsigned long max = 0;
    explicit Channel(unsigned long mask)
    {
        while (mask && !((mask >> shift) & 1))
            ++shift;
        max = mask >> shift;
    }
    unsigned get(unsigned long pixel) const { return max ? static_cast<unsigned>(((pixel >> shift) & max) * 255 / max) : 0; }
    unsigned long put(unsigned value) const { return max ? ((value * max + 127) / 255) << shift : 0; }
};

// Draws text with the TrueType font, blended into what is under it. When
// the core just filled the area with one colour (the news ticker, every
// frame) the picture is made here and only sent; otherwise the area is read
// back first. The GC's clip still holds.
void drawSmoothText(Drawable target, GC gc, int x, int y, ww::ui::Color color, const std::vector<char32_t> &text,
                    int lineHeight, const XRectangle *clip, const ww::ui::Color *background)
{
    const int cw = textFont.advance(U'0', lineHeight);
    const int bw = cw * static_cast<int>(text.size()) + lineHeight / 2, bh = lineHeight + lineHeight / 4;
    int cx = 0, cy = 0, cw2 = screenW, ch2 = screenH; // the drawable is never larger than the screen
    if (clip) {
        cx = clip->x;
        cy = clip->y;
        cw2 = clip->width;
        ch2 = clip->height;
    }
    const int x0 = std::max({x, cx, 0}), y0 = std::max({y, cy, 0});
    const int x1 = std::min({x + bw, cx + cw2, screenW}), y1 = std::min({y + bh, cy + ch2, screenH});
    if (x1 <= x0 || y1 <= y0)
        return;
    const auto w = static_cast<unsigned>(x1 - x0), h = static_cast<unsigned>(y1 - y0);
    Visual *visual = DefaultVisual(dpy, DefaultScreen(dpy)); // an image of a pixmap has no masks of its own
    const Channel red(visual->red_mask), green(visual->green_mask), blue(visual->blue_mask);
    XImage *img = nullptr;
    if (background) {
        img = XCreateImage(dpy, visual, static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy))), ZPixmap, 0,
                           nullptr, w, h, 32, 0);
        if (img) {
            img->data = static_cast<char *>(std::malloc(static_cast<std::size_t>(img->bytes_per_line) * h));
            if (!img->data) {
                XDestroyImage(img);
                img = nullptr;
            }
        }
        if (img) {
            const unsigned long fill = red.put(background->r) | green.put(background->g) | blue.put(background->b);
            for (unsigned py = 0; py < h; ++py)
                for (unsigned px = 0; px < w; ++px)
                    XPutPixel(img, static_cast<int>(px), static_cast<int>(py), fill);
        }
    }
    if (!img)
        img = XGetImage(dpy, target, x0, y0, w, h, AllPlanes, ZPixmap);
    if (!img)
        return;
    const int baseline = y + textFont.ascent(lineHeight);
    int pen = x;
    for (char32_t cp : text) {
        const auto &g = glyphFor(cp, lineHeight);
        for (int gy = 0; gy < g.height; ++gy) {
            const int py = baseline - g.top + gy - y0;
            if (py < 0 || py >= img->height)
                continue;
            for (int gx = 0; gx < g.width; ++gx) {
                const int px = pen + g.left + gx - x0;
                const unsigned a = g.alpha[static_cast<std::size_t>(gy) * static_cast<std::size_t>(g.width) +
                                           static_cast<std::size_t>(gx)];
                if (!a || px < 0 || px >= img->width)
                    continue;
                const unsigned long under = XGetPixel(img, px, py);
                const auto mix = [&](const Channel &c, unsigned fg) {
                    return c.put((c.get(under) * (255 - a) + fg * a + 127) / 255);
                };
                XPutPixel(img, px, py, mix(red, color.r) | mix(green, color.g) | mix(blue, color.b));
            }
        }
        pen += cw;
    }
    XPutImage(dpy, target, gc, img, 0, 0, x0, y0, w, h);
    XDestroyImage(img);
}

ww::ui::FontMetrics x11Measure(int size)
{
    if (size <= 0)
        return admin.metrics;
    if (textFont.valid())
        return {textFont.advance(U'0', size), size};
    const SizedFont f = fontFor(size);
    if (!f.font)
        return admin.metrics;
    return {f.font->max_bounds.width, f.font->ascent + f.font->descent};
}

// Paints a core DisplayList into a drawable with core X calls.
void paintList(const ww::ui::DisplayList &list, Drawable target, GC gc)
{
    XRectangle clipRect{};
    bool clipped = false;
    // Plain fills so far, and the big text drawn since: the colour under a
    // new text is known when the last fill under it covers it whole and no
    // earlier text overlaps it.
    struct Painted { ww::Rect rect; ww::ui::Color color; bool fill; };
    std::vector<Painted> painted;
    const auto overlaps = [](const ww::Rect &a, const ww::Rect &b) {
        return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
    };
    const auto knownBackground = [&](const ww::Rect &box) -> const ww::ui::Color * {
        for (auto it = painted.rbegin(); it != painted.rend(); ++it) {
            if (!overlaps(it->rect, box))
                continue;
            if (!it->fill)
                return nullptr;
            const ww::Rect &f = it->rect;
            const bool covers = f.x <= box.x && f.y <= box.y && f.x + f.width >= box.x + box.width &&
                                f.y + f.height >= box.y + box.height;
            return covers ? &it->color : nullptr;
        }
        return nullptr;
    };
    for (const auto &cmd : list.commands()) {
        XSetForeground(dpy, gc, pixelFor(cmd.color));
        const auto &r = cmd.rect;
        switch (cmd.kind) {
        case ww::ui::DrawCommand::Kind::Fill:
            XFillRectangle(dpy, target, gc, r.x, r.y, static_cast<unsigned>(std::max(0, r.width)),
                           static_cast<unsigned>(std::max(0, r.height)));
            painted.push_back({r, cmd.color, true});
            break;
        case ww::ui::DrawCommand::Kind::Frame:
            painted.push_back({r, cmd.color, false}); // lines: what is under them is no longer one colour
            for (int i = 0; i < cmd.thickness && r.width - 2 * i > 1 && r.height - 2 * i > 1; ++i)
                XDrawRectangle(dpy, target, gc, r.x + i, r.y + i,
                               static_cast<unsigned>(r.width - 1 - 2 * i),
                               static_cast<unsigned>(r.height - 1 - 2 * i));
            break;
        case ww::ui::DrawCommand::Kind::Text: {
            const auto codePoints = decodeUtf8(cmd.text);
            const int smoothSize = cmd.size > 0 ? cmd.size : adminTextSize;
            if (smoothSize > 0 && textFont.valid() && DefaultVisual(dpy, DefaultScreen(dpy))->c_class == TrueColor) {
                const ww::Rect box{r.x, r.y,
                                   textFont.advance(U'0', smoothSize) * static_cast<int>(codePoints.size()) + smoothSize / 2,
                                   smoothSize + smoothSize / 4};
                const ww::ui::Color *under = knownBackground(box);
                const ww::ui::Color background = under ? *under : ww::ui::Color{};
                // Admin View's line has 2 pixels more than the text: 1 above, as with the core font.
                drawSmoothText(target, gc, r.x, r.y + (cmd.size > 0 ? 0 : 1), cmd.color, codePoints, smoothSize,
                               clipped ? &clipRect : nullptr, under ? &background : nullptr);
                painted.push_back({box, cmd.color, false});
                break;
            }
            const SizedFont f = fontFor(cmd.size);
            const int ascent = f.font ? f.font->ascent : admin.ascent;
            if (f.font)
                XSetFont(dpy, gc, f.font->fid);
            if (f.unicode) {
                std::vector<XChar2b> text;
                for (char32_t cp : codePoints) {
                    const auto c = cp > 0xFFFF ? char32_t('?') : cp;
                    text.push_back({static_cast<unsigned char>(c >> 8), static_cast<unsigned char>(c & 0xFF)});
                }
                XDrawString16(dpy, target, gc, r.x, r.y + ascent + 1, text.data(),
                              static_cast<int>(text.size()));
            } else {
                std::string latin1;
                for (char32_t cp : codePoints)
                    latin1.push_back(cp < 0x100 ? static_cast<char>(cp) : '?'); // æøå are Latin-1
                XDrawString(dpy, target, gc, r.x, r.y + ascent + 1, latin1.data(),
                            static_cast<int>(latin1.size()));
            }
            break;
        }
        case ww::ui::DrawCommand::Kind::Clip:
            if (r.width > 0 && r.height > 0) {
                XRectangle clip{static_cast<short>(r.x), static_cast<short>(r.y), static_cast<unsigned short>(r.width),
                                static_cast<unsigned short>(r.height)};
                XSetClipRectangles(dpy, gc, 0, 0, &clip, 1, Unsorted);
                clipRect = clip;
                clipped = true;
            } else {
                XSetClipMask(dpy, gc, None);
                clipped = false;
            }
            break;
        case ww::ui::DrawCommand::Kind::Lines:
        case ww::ui::DrawCommand::Kind::Shape: {
            painted.push_back({r, cmd.color, false});
            std::vector<XPoint> points;
            points.reserve(cmd.points.size());
            const auto coord = [](int v) { return static_cast<short>(std::clamp(v, -32768, 32767)); };
            for (const ww::ui::Point &p : cmd.points)
                points.push_back({coord(p.x), coord(p.y)});
            if (cmd.kind == ww::ui::DrawCommand::Kind::Shape) {
                XFillPolygon(dpy, target, gc, points.data(), static_cast<int>(points.size()), Complex, CoordModeOrigin);
            } else {
                // Width 0 is X's fast one-pixel line; wider ones join round.
                XSetLineAttributes(dpy, gc, static_cast<unsigned>(cmd.thickness > 1 ? cmd.thickness : 0), LineSolid,
                                   CapRound, JoinRound);
                XDrawLines(dpy, target, gc, points.data(), static_cast<int>(points.size()), CoordModeOrigin);
                XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
            }
            break;
        }
        case ww::ui::DrawCommand::Kind::Picture: { // a news feed's logo: small, drawn when it is shown
            painted.push_back({r, cmd.color, false});
            const Pixmap picture = pixmapFromBgra(*cmd.picture, r.width, r.height, gc);
            XCopyArea(dpy, picture, target, gc, 0, 0, static_cast<unsigned>(r.width), static_cast<unsigned>(r.height),
                      r.x, r.y);
            XFreePixmap(dpy, picture);
            break;
        }
        }
    }
    XSetClipMask(dpy, gc, None);
}

void drawAdmin()
{
    beat("drawing Admin View");
    if (!admin.open || !admin.view)
        return;
    ww::ui::DisplayList list;
    admin.view->render(&list, [](int id) {
        const ww::CellStatus *status = supervisor->find(id);
        if (!status)
            return std::string();
        std::string text = ww::stateName(status->state);
        if (status->state != ww::CellState::Running && !status->lastError.empty())
            text += ": " + status->lastError;
        return text;
    });
    if (!admin.painted || !(list == admin.shown)) {
        paintList(list, admin.buffer, admin.gc);
        admin.shown = std::move(list);
        admin.painted = true;
    }
    XCopyArea(dpy, admin.buffer, admin.window, admin.gc, 0, 0, static_cast<unsigned>(screenW),
              static_cast<unsigned>(screenH), 0, 0);
}

// A B,G,R,255 image as a pixmap. TrueColor 24/32-bit screens (every
// current one) take it in one XPutImage; anything else is drawn in runs.
Pixmap pixmapFromBgra(const std::vector<std::uint8_t> &bgra, int w, int h, GC gc)
{
    const int screen = DefaultScreen(dpy);
    Visual *visual = DefaultVisual(dpy, screen);
    const int depth = DefaultDepth(dpy, screen);
    const Pixmap pixmap = XCreatePixmap(dpy, root, static_cast<unsigned>(w), static_cast<unsigned>(h),
                                        static_cast<unsigned>(depth));
    if (visual->c_class == TrueColor && depth >= 24 && visual->red_mask == 0xff0000 &&
        visual->green_mask == 0xff00 && visual->blue_mask == 0xff) {
        auto *data = static_cast<char *>(std::malloc(bgra.size()));
        if (data) {
            std::memcpy(data, bgra.data(), bgra.size());
            XImage *image = XCreateImage(dpy, visual, static_cast<unsigned>(depth), ZPixmap, 0, data,
                                         static_cast<unsigned>(w), static_cast<unsigned>(h), 32, w * 4);
            if (image && image->bits_per_pixel == 32) {
                image->byte_order = LSBFirst; // our bytes are B,G,R,X; Xlib swaps for the server
                XPutImage(dpy, pixmap, gc, image, 0, 0, 0, 0, static_cast<unsigned>(w), static_cast<unsigned>(h));
                XDestroyImage(image); // frees data
                return pixmap;
            }
            if (image)
                XDestroyImage(image);
            else
                std::free(data);
        }
    }
    for (int y = 0; y < h; ++y) {
        int x = 0;
        while (x < w) {
            const std::uint8_t *p = bgra.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
            int run = 1;
            while (x + run < w && std::memcmp(p, p + run * 4, 3) == 0)
                ++run;
            XSetForeground(dpy, gc, pixelFor({p[2], p[1], p[0]}));
            XFillRectangle(dpy, pixmap, gc, x, y, static_cast<unsigned>(run), 1);
            x += run;
        }
    }
    return pixmap;
}

// v4: the text is painted once into a column (with the sized core fonts), then
// every frame of every crawl is made from it.
void loadCrawlText()
{
    const std::string logo = logoPathFor(profilePathForSave);
    const std::string file = logo.substr(0, logo.size() - 8) + ww::image::stoyFileName(ww::image::StoyStyle::Crawl);
    std::string text, error;
    ww::NativeFileSystem fs;
    if (!fs.read(file, &text, &error))
        log("scramble v4: cannot read %s (%s), showing the built-in text", file.c_str(), error.c_str());
    int w = 0, h = 0;
    const ww::ui::DisplayList list = ww::image::crawlColumn(ww::image::crawlLines(text), 48, x11Measure, &w, &h);
    const int screen = DefaultScreen(dpy);
    const Pixmap column = XCreatePixmap(dpy, root, static_cast<unsigned>(w), static_cast<unsigned>(h),
                                        static_cast<unsigned>(DefaultDepth(dpy, screen)));
    GC gc = XCreateGC(dpy, column, 0, nullptr);
    paintList(list, column, gc);
    std::vector<std::uint8_t> bgra(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
    if (XImage *image = XGetImage(dpy, column, 0, 0, static_cast<unsigned>(w), static_cast<unsigned>(h), AllPlanes, ZPixmap)) {
        const unsigned long mask = DefaultVisual(dpy, screen)->green_mask;
        const int shift = mask ? __builtin_ctzl(mask) : 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                bgra[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4 + 1] =
                    static_cast<std::uint8_t>(((XGetPixel(image, x, y) & mask) >> shift) & 0xff);
        XDestroyImage(image);
    }
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, column);
    crawlText = ww::image::grayFromBgra(bgra.data(), w, h, w * 4);
    crawlStart = Clock::now();
}

std::string logoPathFor(const std::string &profilePath)
{
    const auto slash = profilePath.find_last_of('/');
    return (slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1)) + "logo.png";
}

void loadLogo(const std::string &path);

void reloadLogo()
{
    for (auto &entry : wall.scaled)
        if (entry.second.first != None)
            XFreePixmap(dpy, entry.second.first);
    wall.scaled.clear();
    wall.logo = {};
    loadLogo(logoPathFor(profilePathForSave));
    log("logo %s", wall.logo.width > 0 ? "changed" : "removed");
    wall.dirty = true;
}

void loadLogo(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return; // no logo: empty cells say so in text
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    if (!ww::image::decodePng(data, &wall.logo, &error)) {
        log("logo %s: %s", path.c_str(), error.c_str());
        wall.logo = {};
        return;
    }
    log("logo %s: %dx%d", path.c_str(), wall.logo.width, wall.logo.height);
}

// Applets' size wishes (app.json "size"), as the wall fits videos on macOS:
// the cells glide to where every wish fits as well as the grid allows, and
// a note says what happened and how to keep it.
ww::fitting::VideoFit shapeFit;
Clock::time_point appletFitDue{}; // when to look at the wishes (a moment after the cells start)
struct Glide
{
    bool on = false;
    ww::LayoutModel from, to;
    Clock::time_point start;
} glide;
struct WallNote
{
    Window window = None;
    Pixmap picture = None;
    Clock::time_point until;
} wallNote;

void hideWallNote()
{
    if (wallNote.window != None)
        XDestroyWindow(dpy, wallNote.window);
    if (wallNote.picture != None)
        XFreePixmap(dpy, wallNote.picture);
    wallNote = {};
}

// A note at the bottom of the wall for a few seconds: what the wall did.
void showWallNote(const std::string &text)
{
    hideWallNote();
    if (text.empty() || stoyOn)
        return;
    const int size = ww::ui::typographyFor(profile.textSize, screenH).small; // the wall's small text
    const ww::ui::FontMetrics m = x11Measure(size);
    const int pad = size / 2 + 6;
    const int w = std::min(screenW - 40, ww::ui::textLength(text) * m.charWidth + 2 * pad);
    const int h = m.lineHeight + 2 * pad;
    const int x = (screenW - w) / 2, y = screenH - h - 30;
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    wallNote.window = XCreateWindow(dpy, root, x, y, static_cast<unsigned>(w), static_cast<unsigned>(h), 0,
                                    CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect, &attrs);
    XStoreName(dpy, wallNote.window, "WonderWall note");
    wallNote.picture = XCreatePixmap(dpy, wallNote.window, static_cast<unsigned>(w), static_cast<unsigned>(h),
                                     static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy))));
    ww::ui::DisplayList list;
    list.fill({0, 0, w, h}, ww::ui::colors::panel);
    list.frame({0, 0, w, h}, ww::ui::colors::running, 2);
    list.text(pad, pad, ww::ui::colors::text, text, size);
    paintList(list, wallNote.picture, wall.gc);
    XSetWindowBackgroundPixmap(dpy, wallNote.window, wallNote.picture);
    XMapRaised(dpy, wallNote.window);
    wallNote.until = Clock::now() + std::chrono::seconds(6);
}

// Every applet's wish for its cell's shape, fitted together (with any video
// counted before), and a word where a cell has fewer lines than its applet
// would like. Not while Admin View is open or the screen is scrambled.
void fitApplets()
{
    if (admin.open || stoyOn || glide.on) {
        appletFitDue = Clock::now() + std::chrono::seconds(1); // later
        return;
    }
    const ww::Rect area{0, 0, screenW, screenH};
    const ww::ui::Typography type = ww::ui::typographyFor(profile.textSize, screenH);
    ww::fitting::VideoFit::Change change;
    bool moved = false;
    for (const auto &app : profile.apps)
        if (app.aspectMax > 0 && app.problem.empty() &&
            shapeFit.appletWants(profile.layout, area, app.cell, app.aspectMin, app.aspectMax, &change))
            moved = true; // each call counts every wish so far: the last change has them all
    const ww::LayoutModel after = moved ? change.layout : profile.layout;
    std::string note = moved ? change.message : std::string();
    for (const auto &app : profile.apps) {
        if (app.minLines <= 0 || !app.problem.empty())
            continue;
        const int lines = ww::fitting::linesThatFit(after.cellRect(app.cell, area).height,
                                                    type.size(static_cast<ww::ui::TextLevel>(app.textLevel)));
        if (lines < app.minLines) {
            const std::string word = "Cell " + std::to_string(app.cell) + " has room for " + std::to_string(lines) +
                                     " lines; " + (app.name.empty() ? std::string("its applet") : "'" + app.name + "'") +
                                     " would like " + std::to_string(app.minLines) + ".";
            log("%s", word.c_str());
            note += (note.empty() ? "" : "  ") + word;
        }
    }
    if (moved) {
        log("applets' wishes fit the cells: %s", change.message.c_str());
        glide.on = true;
        glide.from = profile.layout;
        glide.to = change.layout;
        glide.start = Clock::now();
    }
    showWallNote(note);
}

// One step of a glide (the cells move, the apps' windows follow), the
// note's end, and the applets' wishes when they are due.
void stepGlide()
{
    if (wallNote.window != None && (Clock::now() >= wallNote.until || stoyOn))
        hideWallNote();
    if (appletFitDue != Clock::time_point{} && Clock::now() >= appletFitDue) {
        appletFitDue = {};
        fitApplets();
    }
    if (!glide.on)
        return;
    const double t = std::min(1.0, std::chrono::duration<double>(Clock::now() - glide.start).count() / 0.8);
    const double eased = t * t * (3 - 2 * t);
    profile.layout = t < 1 ? ww::fitting::blend(glide.from, glide.to, eased) : glide.to;
    for (const auto &entry : clients)
        applyGeometry(entry.second);
    wall.dirty = true;
    if (t >= 1) {
        glide.on = false;
        updateCellMasks();
    }
}

void initWall(const std::string &profilePath)
{
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = pixelFor(ww::ui::colors::background);
    attrs.event_mask = ExposureMask;
    wall.window = XCreateWindow(dpy, root, 0, 0, static_cast<unsigned>(screenW), static_cast<unsigned>(screenH), 0,
                                CopyFromParent, InputOutput, CopyFromParent,
                                CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
    XStoreName(dpy, wall.window, "WonderWall wall");
    wall.buffer = XCreatePixmap(dpy, wall.window, static_cast<unsigned>(screenW), static_cast<unsigned>(screenH),
                                static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy))));
    wall.gc = XCreateGC(dpy, wall.window, 0, nullptr);
    if (admin.font)
        XSetFont(dpy, wall.gc, admin.font->fid);
    loadLogo(logoPathFor(profilePath));
    XMapWindow(dpy, wall.window);
    XLowerWindow(dpy, wall.window);
    wall.dirty = true;
}

void drawWall()
{
    beat("drawing the wall (clock, logo)");
    if (wall.window == None)
        return;
    wall.dirty = false;
    const std::time_t now = std::time(nullptr);
    wall.shown = now;
    const ww::Rect screen{0, 0, screenW, screenH};
    ww::ui::DisplayList list;
    list.fill(screen, profile.layout.borders() ? ww::ui::colors::divider : ww::ui::colors::background);
    const auto rects = profile.layout.cellRects(screen);
    if (profile.layout.borders()) // the gaps between the cells are the borders
        for (const ww::Rect &r : rects)
            list.fill(r, ww::ui::colors::background);
    const auto &layoutCells = profile.layout.cells();
    std::vector<ww::Rect> logoCells;
    for (std::size_t i = 0; i < layoutCells.size() && i < rects.size(); ++i) {
        const Cell *cell = findCell(layoutCells[i].id);
        if (cell && cell->clock)
            ww::ui::renderClock(&list, rects[i], cell->clockTenths ? ww::ui::localClockTenths(ww::ui::epochSeconds()) : ww::ui::localClock(now),
                                cell->clockTenths ? ww::ui::utcClockTenths(ww::ui::epochSeconds()) : ww::ui::utcClock(now),
                                ww::ui::utcOffsetMinutes(now), admin.metrics);
        else if (cell && cell->countdown)
            ww::ui::renderCountdown(&list, rects[i], cell->countdownTarget - ww::ui::epochSeconds(),
                                    cell->countdownWindow,
                                    ww::ui::countdownTargetLabel(static_cast<std::time_t>(cell->countdownTarget)),
                                    admin.metrics);
        else if (cell && cell->incidents)
            ww::ui::renderIncidents(&list, rects[i], x11Measure);
        else if (cell && cell->ticker)
            ww::ui::renderTicker(&list, rects[i], cell->ticker->items(), cell->ticker->status(), wallSeconds(),
                                 x11Measure);
        else if (cell && cell->globe)
            ww::ui::renderGlobe(&list, rects[i], cell->globe->options(), cell->globe->pins(), wallSeconds(), x11Measure);
        else if (!profile.appForCell(layoutCells[i].id))
            logoCells.push_back(rects[i]);
    }
    paintList(list, wall.buffer, wall.gc);
    if (wall.logo.width > 0) {
        for (const ww::Rect &r : logoCells) {
            const auto key = std::make_pair(r.width, r.height);
            auto it = wall.scaled.find(key);
            if (it == wall.scaled.end()) {
                const ww::image::Rgba small = ww::image::scaleToFit(wall.logo, r.width * 6 / 10, r.height * 6 / 10);
                Pixmap pm = None;
                if (small.width > 0)
                    pm = pixmapFromBgra(ww::image::toBgra(small, ww::ui::colors::background), small.width, small.height,
                                        wall.gc);
                it = wall.scaled.emplace(key, std::make_pair(pm, std::make_pair(small.width, small.height))).first;
            }
            const auto &[pm, size] = it->second;
            if (pm != None)
                XCopyArea(dpy, pm, wall.buffer, wall.gc, 0, 0, static_cast<unsigned>(size.first),
                          static_cast<unsigned>(size.second), r.x + (r.width - size.first) / 2,
                          r.y + (r.height - size.second) / 2);
        }
    }
    XCopyArea(dpy, wall.buffer, wall.window, wall.gc, 0, 0, static_cast<unsigned>(screenW),
              static_cast<unsigned>(screenH), 0, 0);
}

// News cells move (a ticker scrolls, a carousel slides): about 30 times a
// second only those cells are drawn again and copied to the screen. Returns
// whether any cell is moving, so the main loop wakes up often enough.
bool drawTickers()
{
    beat("drawing the news");
    if (wall.window == None)
        return false;
    static std::map<int, bool> moving; // cell id -> moved in the last frame
    const ww::Rect screen{0, 0, screenW, screenH};
    const auto rects = profile.layout.cellRects(screen);
    const auto &layoutCells = profile.layout.cells();
    const double now = wallSeconds();
    bool any = false;
    for (std::size_t i = 0; i < layoutCells.size() && i < rects.size(); ++i) {
        const Cell *cell = findCell(layoutCells[i].id);
        if (cell && cell->clock && cell->clockTenths) { // the tenths run: a frame each time
            any = true;
            const double precise = ww::ui::epochSeconds();
            const std::time_t whole = static_cast<std::time_t>(precise);
            ww::ui::DisplayList list;
            ww::ui::renderClock(&list, rects[i], ww::ui::localClockTenths(precise), ww::ui::utcClockTenths(precise),
                                ww::ui::utcOffsetMinutes(whole), admin.metrics);
            paintList(list, wall.buffer, wall.gc);
            const ww::Rect &r = rects[i];
            XCopyArea(dpy, wall.buffer, wall.window, wall.gc, r.x, r.y, static_cast<unsigned>(r.width),
                      static_cast<unsigned>(r.height), r.x, r.y);
            continue;
        }
        if (cell && cell->countdown) { // the hundredths run: a frame each time, until a little after zero
            const double remaining = cell->countdownTarget - ww::ui::epochSeconds();
            if (remaining < -0.5)
                continue;
            any = true;
            ww::ui::DisplayList list;
            ww::ui::renderCountdown(&list, rects[i], remaining, cell->countdownWindow,
                                    ww::ui::countdownTargetLabel(static_cast<std::time_t>(cell->countdownTarget)),
                                    admin.metrics);
            paintList(list, wall.buffer, wall.gc);
            const ww::Rect &r = rects[i];
            XCopyArea(dpy, wall.buffer, wall.window, wall.gc, r.x, r.y, static_cast<unsigned>(r.width),
                      static_cast<unsigned>(r.height), r.x, r.y);
            continue;
        }
        const ww::Rect &r = rects[i];
        if (cell && cell->globe && cell->globe->animating()) { // it turns, or its pins pulse
            any = true;
            ww::ui::DisplayList list;
            ww::ui::renderGlobe(&list, r, cell->globe->options(), cell->globe->pins(), now, x11Measure);
            paintList(list, wall.buffer, wall.gc);
            XCopyArea(dpy, wall.buffer, wall.window, wall.gc, r.x, r.y, static_cast<unsigned>(r.width),
                      static_cast<unsigned>(r.height), r.x, r.y);
            continue;
        }
        if (!cell || !cell->ticker)
            continue;
        const bool animating = ww::ui::tickerAnimating(r, cell->ticker->items().size(), now);
        bool &was = moving[cell->id];
        if (!animating && !was)
            continue;
        was = animating; // one more frame after the slide, so it ends in place
        any = any || animating;
        ww::ui::DisplayList list;
        ww::ui::renderTicker(&list, r, cell->ticker->items(), cell->ticker->status(), now, x11Measure);
        paintList(list, wall.buffer, wall.gc);
        XCopyArea(dpy, wall.buffer, wall.window, wall.gc, r.x, r.y, static_cast<unsigned>(r.width),
                  static_cast<unsigned>(r.height), r.x, r.y);
    }
    return any;
}

void initStoy()
{
    XSetWindowAttributes maskAttrs{};
    maskAttrs.override_redirect = True;
    maskAttrs.background_pixel = pixelFor({128, 128, 128});
    maskAttrs.event_mask = ExposureMask;
    stoyMask = XCreateWindow(dpy, root, 0, 0, static_cast<unsigned>(screenW), static_cast<unsigned>(screenH), 0,
                             CopyFromParent, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWBackPixel | CWEventMask, &maskAttrs);
    XStoreName(dpy, stoyMask, "WonderWall scramble");
    stoyGc = XCreateGC(dpy, stoyMask, 0, nullptr);
    for (std::uint32_t seed = 1; seed <= 6; ++seed)
        stoyTiles.push_back(pixmapFromBgra(ww::image::noiseTile(256, seed * 2654435761u, 2), 256, 256, stoyGc));
    XSetFillStyle(dpy, stoyGc, FillTiled);
}

void openAdmin(const char *why)
{
    if (admin.open)
        return;
    stoyBeforeAdmin = stoyOn;
    setStoy(false); // Admin View covers the screen; while scrambled it first only asks
    // Start from the profile as it is now; the catalog is the app allowlist.
    admin.view = std::make_unique<ww::AdminView>(profile, loadedSettings,
                                                 ww::Rect{0, 0, screenW, screenH}, admin.metrics);
    {
        ww::NativeFileSystem fs;
        admin.view->setApplets(ww::findApplets(fs, appletsFolder()));
    }
    if (stoyBeforeAdmin)
        admin.view->requireConfirmation("Admin View shows the layout and the apps. Open it? (Enter opens, Esc keeps it scrambled)");
    admin.open = true;
    XMapRaised(dpy, admin.window);
    XGrabKeyboard(dpy, admin.window, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    log("Admin View opened (%s)", why);
    admin.painted = false;
    drawAdmin();
}

void closeAdmin()
{
    admin.open = false;
    XUngrabKeyboard(dpy, CurrentTime);
    XUnmapWindow(dpy, admin.window);
    log("Admin View closed");
    if (stoyBeforeAdmin) { // back to the mode it was in
        stoyBeforeAdmin = false;
        setStoy(true);
    }
}

void applyAdminAction(const ww::AdminView::Action &action)
{
    using Kind = ww::AdminView::Action::Kind;
    switch (action.kind) {
    case Kind::Save: {
        ww::NativeFileSystem fs;
        std::string error;
        const bool ok = ww::saveProfile(fs, profilePathForSave, action.profile, &error);
        if (ok)
            for (const auto &line : ww::describeProfileChanges(profile, action.profile))
                log("saved in Admin View: %s", line.c_str());
        admin.view->onSaved(ok, error);
        if (ok) {
            // Simplest robust way to apply a new layout: stop every cell,
            // then start WonderWall again with the saved profile.
            log("profile saved; restarting with the new layout");
            restartAfterShutdown = true;
            keepRunning = false;
        } else {
            log("profile save failed: %s", error.c_str());
        }
        break;
    }
    case Kind::SaveSettings: {
        ww::NativeFileSystem fs;
        std::string error;
        const bool ok = ww::saveSettings(fs, settingsPathInUse, action.settings, &error);
        if (ok) {
            for (const auto &line : ww::describeSettingsChanges(loadedSettings, action.settings))
                log("sources saved in Admin View: %s", line.c_str());
            loadedSettings = action.settings;
            // Not a change from outside: the running cells go on until Save.
            fileWatch.reset(fs);
        } else {
            log("saving sources failed: %s", error.c_str());
        }
        const ww::AdminView::Action next = admin.view->onSettingsSaved(ok, error); // a Save that starts the approved cells
        if (next.kind != Kind::Nothing)
            applyAdminAction(next);
        break;
    }
    case Kind::RestartCell: supervisor->restart(action.cell, Clock::now()); break;
    case Kind::Close: closeAdmin(); break;
    case Kind::Quit:
        log("Quit in Admin View");
        keepRunning = false;
        break;
    case Kind::Nothing: break;
    }
}

ww::ui::Key adminKey(KeySym sym)
{
    switch (sym) {
    case XK_Left: return ww::ui::Key::Left;
    case XK_Right: return ww::ui::Key::Right;
    case XK_Up: return ww::ui::Key::Up;
    case XK_Down: return ww::ui::Key::Down;
    case XK_Return: case XK_KP_Enter: return ww::ui::Key::Enter;
    case XK_Escape: return ww::ui::Key::Escape;
    case XK_F10: return ww::ui::Key::F10;
    case XK_Tab: case XK_ISO_Left_Tab: return ww::ui::Key::Tab;
    case XK_BackSpace: return ww::ui::Key::Backspace;
    case XK_Delete: case XK_KP_Delete: return ww::ui::Key::Delete;
    case XK_Home: case XK_KP_Home: return ww::ui::Key::Home;
    case XK_End: case XK_KP_End: return ww::ui::Key::End;
    default: return ww::ui::Key::Unknown;
    }
}

// Returns true if the event belonged to Admin View.
bool handleAdminEvent(const XEvent &event)
{
    if (!admin.open)
        return false;
    ww::ui::InputEvent input;
    switch (event.type) {
    case Expose:
        if (event.xexpose.window != admin.window)
            return false;
        if (event.xexpose.count == 0)
            drawAdmin();
        return true;
    case ButtonPress:
    case ButtonRelease:
        if (event.xbutton.window != admin.window)
            return false;
        if (event.xbutton.button == Button4 || event.xbutton.button == Button5) { // the wheel: a row a notch
            if (event.type != ButtonPress)
                return true;
            input.kind = ww::ui::InputEvent::Kind::Scroll;
            input.x = event.xbutton.x;
            input.y = event.xbutton.y;
            input.rows = event.xbutton.button == Button4 ? -1 : 1;
            break;
        }
        if (event.xbutton.button != Button1)
            return true;
        input.kind = event.type == ButtonPress ? ww::ui::InputEvent::Kind::MouseDown
                                               : ww::ui::InputEvent::Kind::MouseUp;
        input.x = event.xbutton.x;
        input.y = event.xbutton.y;
        input.shift = (event.xbutton.state & ShiftMask) != 0; // a dragged line does not snap
        break;
    case MotionNotify: {
        if (event.xmotion.window != admin.window)
            return false;
        // Moves already queued behind this one: only where the pointer is
        // now counts. Taken only while the next event is such a move, so a
        // click is never handled out of order.
        XMotionEvent motion = event.xmotion;
        while (XPending(dpy) > 0) {
            XEvent next{};
            XPeekEvent(dpy, &next);
            if (next.type != MotionNotify || next.xmotion.window != admin.window)
                break;
            XNextEvent(dpy, &next);
            motion = next.xmotion;
        }
        {   // grid lines that can be dragged show a resize pointer
            static ::Cursor shapes[3] = {None, None, None};
            static int shown = -1;
            const int want = static_cast<int>(admin.view->cursorAt(motion.x, motion.y));
            if (want != shown) {
                static const unsigned glyphs[3] = {XC_left_ptr, XC_sb_h_double_arrow, XC_sb_v_double_arrow};
                if (shapes[want] == None)
                    shapes[want] = XCreateFontCursor(dpy, glyphs[want]);
                XDefineCursor(dpy, admin.window, shapes[want]);
                shown = want;
            }
        }
        input.kind = ww::ui::InputEvent::Kind::MouseMove;
        input.x = motion.x;
        input.y = motion.y;
        input.shift = (motion.state & ShiftMask) != 0;
        break;
    }
    case KeyPress: {
        input.kind = ww::ui::InputEvent::Kind::KeyDown;
        input.key = adminKey(XLookupKeysym(const_cast<XKeyEvent *>(&event.xkey), 0));
        if (input.key == ww::ui::Key::Unknown) {
            // Typed text: the keysym after Shift, AltGr and the layout (XKB),
            // as Unicode. Latin-1 keysyms are their code point (also æ, ø, å);
            // 0x01000000 + code point covers the rest. No input method, so no
            // dead keys.
            char buffer[16];
            KeySym sym = NoSymbol;
            XLookupString(const_cast<XKeyEvent *>(&event.xkey), buffer, sizeof buffer, &sym, nullptr);
            if ((event.xkey.state & ControlMask) && (sym == XK_v || sym == XK_V)) {
                // Ctrl+V: ask the owner of CLIPBOARD for its text; it comes
                // as SelectionNotify (below) and is then sent as typed text.
                XConvertSelection(dpy, XInternAtom(dpy, "CLIPBOARD", False), aUtf8String,
                                  XInternAtom(dpy, "WW_PASTE", False), admin.window, event.xkey.time);
                return true;
            }
            if (event.xkey.state & (ControlMask | Mod1Mask))
                return true; // shortcuts, not text
            std::uint32_t cp = 0;
            if (sym >= 0x20 && sym <= 0xff)
                cp = static_cast<std::uint32_t>(sym);
            else if ((sym & 0xff000000UL) == 0x01000000UL)
                cp = static_cast<std::uint32_t>(sym & 0x00ffffffUL);
            else if (sym >= XK_KP_0 && sym <= XK_KP_9)
                cp = static_cast<std::uint32_t>('0' + (sym - XK_KP_0));
            input.text = ww::ui::utf8(cp);
            if (input.text.empty())
                return true;
            input.kind = ww::ui::InputEvent::Kind::Text;
        }
        break;
    }
    case SelectionNotify: { // the clipboard's text, asked for by Ctrl+V
        if (event.xselection.requestor != admin.window)
            return false;
        if (event.xselection.property == None)
            return true; // nothing on the clipboard, or not as text
        Atom type = None;
        int format = 0;
        unsigned long count = 0, after = 0;
        unsigned char *data = nullptr;
        // Up to 64 KiB, deleted once read; a bigger (INCR) transfer is not text for a field.
        if (XGetWindowProperty(dpy, admin.window, event.xselection.property, 0, 16384, True, AnyPropertyType,
                               &type, &format, &count, &after, &data) == Success && data) {
            if (format == 8 && (type == aUtf8String || type == XA_STRING)) {
                std::string clip(reinterpret_cast<const char *>(data), count);
                if (type == XA_STRING) { // Latin-1
                    std::string converted;
                    for (const unsigned char c : clip)
                        converted += c < 0x80 ? std::string(1, static_cast<char>(c)) : ww::ui::utf8(c);
                    clip = converted;
                }
                input.kind = ww::ui::InputEvent::Kind::Text;
                input.text = ww::ui::pastedText(clip);
            }
            XFree(data);
        }
        if (input.text.empty())
            return true;
        break;
    }
    default:
        return false;
    }
    applyAdminAction(admin.view->handle(input));
    drawAdmin();
    return true;
}

// ---- Frame sync for held windows -------------------------------------------
// Under a compositing desktop (GNOME) a GTK 3 app draws its next frame only
// after the compositor says the last one was shown (_NET_WM_FRAME_DRAWN, for
// the value of the app's extended sync counter). Once WonderWall holds the
// window the desktop no longer says so, and the app froze after its first
// frame: a black cell, typed text never shown. WonderWall says it instead:
// it reads the counter (the SYNC extension's QueryCounter, sent through
// libX11 itself, no other library) and acknowledges each finished frame.

int syncOpcode = 0;
struct FrameSync { XID counter = 0; long long acknowledged = -1; };
std::map<Window, FrameSync> frameSync;

bool queryCounter(XID counter, long long *value)
{
    if (!syncOpcode)
        return false;
    LockDisplay(dpy);
    auto *req = static_cast<xReq *>(_XGetRequest(dpy, static_cast<CARD8>(syncOpcode), 8));
    req->data = 5; // X_SyncQueryCounter
    *reinterpret_cast<CARD32 *>(reinterpret_cast<char *>(req) + 4) = static_cast<CARD32>(counter);
    xGenericReply reply{};
    const bool ok = _XReply(dpy, reinterpret_cast<xReply *>(&reply), 0, xTrue) != 0;
    UnlockDisplay(dpy);
    SyncHandle();
    if (ok) // value: high INT32, then low CARD32
        *value = static_cast<long long>(static_cast<std::int32_t>(reply.data00)) * 4294967296LL +
                 static_cast<long long>(reply.data01);
    return ok;
}

void watchFrameSync(Window window)
{
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = nullptr;
    if (XGetWindowProperty(dpy, window, aNetWmSyncRequestCounter, 0, 2, False, XA_CARDINAL, &type, &format, &count,
                           &after, &data) == Success && data) {
        if (format == 32 && count == 2) // basic and extended counter: the app waits for frames
            frameSync[window].counter = static_cast<XID>(reinterpret_cast<unsigned long *>(data)[1]);
        XFree(data);
    }
}

// A frame is finished when the extended counter is even; tell the app once.
bool acknowledgeFrames()
{
    if (frameSync.empty())
        return false;
    for (auto it = frameSync.begin(); it != frameSync.end();) {
        if (!clients.count(it->first)) {
            it = frameSync.erase(it);
            continue;
        }
        long long value = 0;
        if (queryCounter(it->second.counter, &value) && value % 2 == 0 && value != it->second.acknowledged) {
            it->second.acknowledged = value;
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            const unsigned long long micros =
                static_cast<unsigned long long>(now.tv_sec) * 1000000ULL + static_cast<unsigned long long>(now.tv_nsec) / 1000ULL;
            XClientMessageEvent drawn{};
            drawn.type = ClientMessage;
            drawn.window = it->first;
            drawn.message_type = aNetWmFrameDrawn;
            drawn.format = 32;
            drawn.data.l[0] = static_cast<long>(value & 0xFFFFFFFFLL);
            drawn.data.l[1] = static_cast<long>((value >> 32) & 0xFFFFFFFFLL);
            drawn.data.l[2] = static_cast<long>(micros & 0xFFFFFFFFULL);
            drawn.data.l[3] = static_cast<long>(micros >> 32);
            XSendEvent(dpy, it->first, False, NoEventMask, reinterpret_cast<XEvent *>(&drawn));
        }
        ++it;
    }
    return true;
}

// ---- Embed mode ----------------------------------------------------------

bool hasPid(Window window)
{
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = nullptr;
    const bool has = XGetWindowProperty(dpy, window, aNetWmPid, 0, 1, False, XA_CARDINAL, &type, &format, &count,
                                        &after, &data) == Success && data && count == 1;
    if (data)
        XFree(data);
    return has;
}

// The cell whose process tree owns the window, by its _NET_WM_PID only.
int cellByPid(Window window)
{
    const pid_t windowOwner = windowPid(window);
    pid_t pid = windowOwner;
    for (int depth = 0; pid > 1 && depth < 32; ++depth) {
        for (size_t i = 0; i < cells.size(); ++i)
            if (cells[i].pid > 0 && cells[i].pid == pid)
                return static_cast<int>(i);
        pid = parentOf(pid);
    }
    return cellBySession(windowOwner);
}

// Take a cell's app window out of the desktop into the stage. First the
// desktop's window manager must let go of it (ICCCM withdrawal: the window
// is unmapped, and the manager takes it out of its frame and forgets it);
// then it is moved into the stage. Taking it while still managed makes the
// manager put it back. In the save set it returns to the desktop by itself
// if WonderWall ends unexpectedly.
void takeIn(Window window)
{
    beat("taking a window in from the desktop");
    withdrawing.erase(window);
    adopted.insert(window);
    XAddToSaveSet(dpy, window);
    XReparentWindow(dpy, window, stage, 0, 0);
    log("took window 0x%lx in from the desktop", window);
    manage(window);
    watchFrameSync(window);
}

void adopt(Window window)
{
    if (window == stage || adopted.count(window) || withdrawing.count(window) || clients.count(window) ||
        foreign.count(window))
        return;
    if (cellByPid(window) < 0) {
        // The user's own window (or one without _NET_WM_PID): a window
        // never changes owner, so it is not looked at again.
        if (windowPid(window) > 0 || foreign.size() < 4096)
            foreign.insert(window);
        return;
    }
    XWindowAttributes attrs{};
    if (!XGetWindowAttributes(dpy, window, &attrs) || attrs.override_redirect || attrs.map_state != IsViewable)
        return;
    withdrawing[window] = std::chrono::steady_clock::now();
    XSelectInput(dpy, window, StructureNotifyMask | PropertyChangeMask); // to see the manager let go
    XUnmapWindow(dpy, window);
    XUnmapEvent unmap{}; // the synthetic UnmapNotify ICCCM asks for, for managers that wait for it
    unmap.type = UnmapNotify;
    unmap.display = dpy;
    unmap.event = desktopRoot;
    unmap.window = window;
    XSendEvent(dpy, desktopRoot, False, SubstructureRedirectMask | SubstructureNotifyMask,
               reinterpret_cast<XEvent *>(&unmap));
}

// A window being withdrawn: the manager put it back on the desktop (its
// parent is the root again), or it has had long enough.
void finishWithdrawals(bool timeoutOnly)
{
    const auto now = std::chrono::steady_clock::now();
    std::vector<Window> ready;
    for (const auto &[window, since] : withdrawing) {
        Window rootReturn, parent = None, *children = nullptr;
        unsigned n = 0;
        if (!XQueryTree(dpy, window, &rootReturn, &parent, &children, &n)) {
            ready.push_back(window); // gone: takeIn fails harmlessly, manage ignores it
            continue;
        }
        if (children)
            XFree(children);
        if ((!timeoutOnly && parent == desktopRoot) || now - since > std::chrono::milliseconds(1500))
            ready.push_back(window);
    }
    for (Window window : ready) {
        XWindowAttributes attrs{};
        if (XGetWindowAttributes(dpy, window, &attrs))
            takeIn(window);
        else
            withdrawing.erase(window);
    }
}

// Desktop windows of the cells' apps: the clients the window manager lists,
// and (for one that keeps no list) the windows one or two levels down.
void adoptFromDesktop()
{
    if (!embedMode)
        return;
    beat("looking for the cells' windows on the desktop");
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = nullptr;
    if (XGetWindowProperty(dpy, desktopRoot, aNetClientList, 0, 4096, False, XA_WINDOW, &type, &format, &count, &after,
                           &data) == Success && data) {
        const auto *list = reinterpret_cast<const unsigned long *>(data);
        std::vector<Window> windows(list, list + (format == 32 ? count : 0));
        XFree(data);
        for (Window w : windows)
            adopt(w);
        if (!windows.empty())
            return; // the desktop lists its windows: no need to walk the tree
    }
    Window rootReturn, parent, *children = nullptr;
    unsigned n = 0;
    if (!XQueryTree(dpy, desktopRoot, &rootReturn, &parent, &children, &n))
        return;
    std::vector<Window> top(children, children + n);
    if (children)
        XFree(children);
    for (Window frame : top) {
        if (frame == stage || foreign.count(frame))
            continue;
        if (hasPid(frame)) {
            adopt(frame);
            continue;
        }
        Window *inner = nullptr;
        unsigned m = 0;
        if (XQueryTree(dpy, frame, &rootReturn, &parent, &inner, &m)) {
            std::vector<Window> kids(inner, inner + m);
            if (inner)
                XFree(inner);
            for (Window w : kids)
                if (hasPid(w))
                    adopt(w);
        }
    }
}

// The desktop's window manager by its own name (_NET_SUPPORTING_WM_CHECK), for
// the log: "KWin", "GNOME Shell" ...; empty if it gives none.
std::string desktopWmName()
{
    std::string name;
    Atom type = None;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char *data = nullptr;
    if (XGetWindowProperty(dpy, desktopRoot, aNetSupportingWmCheck, 0, 1, False, XA_WINDOW, &type, &format, &count,
                           &after, &data) != Success || !data)
        return name;
    const Window check = format == 32 && count == 1 ? static_cast<Window>(*reinterpret_cast<unsigned long *>(data)) : None;
    XFree(data);
    data = nullptr;
    if (check != None && XGetWindowProperty(dpy, check, aNetWmName, 0, 64, False, aUtf8String, &type, &format, &count,
                                            &after, &data) == Success && data) {
        if (format == 8)
            name.assign(reinterpret_cast<const char *>(data), count);
        XFree(data);
    }
    return name;
}

void createStage()
{
    XSetWindowAttributes attrs{};
    attrs.background_pixel = BlackPixel(dpy, DefaultScreen(dpy));
    attrs.event_mask =
        SubstructureRedirectMask | SubstructureNotifyMask | StructureNotifyMask | KeyPressMask | FocusChangeMask;
    stage = XCreateWindow(dpy, desktopRoot, 0, 0, static_cast<unsigned>(screenW), static_cast<unsigned>(screenH), 0,
                          CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &attrs);
    XStoreName(dpy, stage, "WonderWall");
    XChangeProperty(dpy, stage, aNetWmName, aUtf8String, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char *>("WonderWall"), 10);
    XClassHint hint{const_cast<char *>("wonderwall"), const_cast<char *>("WonderWall")};
    XSetClassHint(dpy, stage, &hint);
    const unsigned long pid = static_cast<unsigned long>(getpid());
    XChangeProperty(dpy, stage, aNetWmPid, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(&pid), 1);
    const unsigned long fullscreen = aNetWmStateFullscreen; // the desktop shows it over the whole screen
    XChangeProperty(dpy, stage, aNetWmState, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char *>(&fullscreen), 1);
    Atom protocols[] = {aWmDeleteWindow, aWmTakeFocus}; // closing the window quits WonderWall
    XSetWMProtocols(dpy, stage, protocols, 2);
    XWMHints hints{};
    hints.flags = InputHint;
    hints.input = False; // the keyboard goes to the app windows inside, see focus()
    XSetWMHints(dpy, stage, &hints);
    XMapWindow(dpy, stage);
    // Ask again once it is shown: some desktops (GNOME after a restart)
    // only honour a request made to a mapped window.
    XClientMessageEvent fs{};
    fs.type = ClientMessage;
    fs.window = stage;
    fs.message_type = aNetWmState;
    fs.format = 32;
    fs.data.l[0] = 1; // add
    fs.data.l[1] = static_cast<long>(aNetWmStateFullscreen);
    fs.data.l[3] = 1; // from an application
    XSendEvent(dpy, desktopRoot, False, SubstructureRedirectMask | SubstructureNotifyMask,
               reinterpret_cast<XEvent *>(&fs));
    // Fullscreen requests from the apps and the desktop's list of windows.
    XSelectInput(dpy, desktopRoot, SubstructureNotifyMask | PropertyChangeMask);
    root = stage;
}

// Embed mode: everything is laid out for the size the desktop actually gives
// the WonderWall window (it may keep a top bar or a dock free, or not make
// it fullscreen at all), and laid out again when that changes.
void followStageSize(int w, int h)
{
    if (w <= 0 || h <= 0 || (w == screenW && h == screenH))
        return;
    log("the WonderWall window is %dx%d: laying out the wall for it", w, h);
    screenW = w;
    screenH = h;
    ww::ui::setWallTypography(ww::ui::typographyFor(profile.textSize, screenH), x11Measure);
    const auto depth = static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy)));
    XResizeWindow(dpy, wall.window, static_cast<unsigned>(w), static_cast<unsigned>(h));
    XFreePixmap(dpy, wall.buffer);
    wall.buffer = XCreatePixmap(dpy, wall.window, static_cast<unsigned>(w), static_cast<unsigned>(h), depth);
    wall.dirty = true;
    XResizeWindow(dpy, admin.window, static_cast<unsigned>(w), static_cast<unsigned>(h));
    XFreePixmap(dpy, admin.buffer);
    admin.buffer = XCreatePixmap(dpy, admin.window, static_cast<unsigned>(w), static_cast<unsigned>(h), depth);
    admin.painted = false;
    if (admin.view)
        admin.view->setScreen({0, 0, w, h});
    XResizeWindow(dpy, stoyMask, static_cast<unsigned>(w), static_cast<unsigned>(h));
    if (stoyOn) { // the whole-screen look is made for its size
        setStoy(false);
        setStoy(true);
    }
    updateCellMasks();
    for (auto &[window, client] : clients)
        applyGeometry(client);
    if (admin.open)
        drawAdmin();
    drawWall();
}

void handleEvent(XEvent &event)
{
    if (handleAdminEvent(event))
        return;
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
    case ConfigureNotify:
        if (embedMode && event.xconfigure.window == stage)
            followStageSize(event.xconfigure.width, event.xconfigure.height);
        // Something changed its stacking (e.g. an override-redirect popup
        // raising itself): the masks must stay on top, Admin View above the
        // cell masks.
        if ((stoyOn || !cellMasks.empty()) && event.xconfigure.event == root && !isOurMask(event.xconfigure.window) &&
            event.xconfigure.window != admin.window) {
            raiseStoy();
            if (admin.open && !stoyOn)
                XRaiseWindow(dpy, admin.window);
        }
        break;
    case Expose:
        if (event.xexpose.count == 0 && event.xexpose.window == wall.window)
            drawWall();
        else if (event.xexpose.count == 0 && isOurMask(event.xexpose.window))
            drawStoy();
        break;
    case MapNotify:
        if (embedMode && event.xmap.event != root) { // a desktop window appeared
            adoptFromDesktop();
            break;
        }
        if (event.xmap.window != wall.window)
            XLowerWindow(dpy, wall.window); // the wall stays under every app
        raiseStoy();
        if (admin.open)
            XRaiseWindow(dpy, admin.window); // Admin View stays on top of new windows
        break;
    case UnmapNotify:
        if (withdrawing.count(event.xunmap.window))
            break; // our own withdrawal from the desktop
        if (embedMode && clients.count(event.xunmap.window)) {
            // A late notice of the withdrawal (or of the move into the
            // stage): the window is shown again, so it stays ours.
            XWindowAttributes attrs{};
            if (XGetWindowAttributes(dpy, event.xunmap.window, &attrs) && attrs.map_state == IsViewable)
                break;
        }
        if (event.xunmap.event == root || clients.count(event.xunmap.window))
            unmanage(event.xunmap.window);
        break;
    case DestroyNotify:
        if (event.xdestroywindow.window == focusedClient)
            focusedClient = None;
        unmanage(event.xdestroywindow.window);
        adopted.erase(event.xdestroywindow.window);
        foreign.erase(event.xdestroywindow.window);
        break;
    case PropertyNotify:
        if (embedMode && event.xproperty.window == desktopRoot && event.xproperty.atom == aNetClientList)
            adoptFromDesktop();
        break;
    case ReparentNotify:
        if (embedMode && withdrawing.count(event.xreparent.window) && event.xreparent.parent == desktopRoot)
            finishWithdrawals(false); // the desktop let go of it
        break;
    case ClientMessage:
        if (embedMode && event.xclient.window == stage && event.xclient.message_type == aWmProtocols &&
            static_cast<Atom>(event.xclient.data.l[0]) == aWmTakeFocus) {
            // The desktop gives WonderWall the keyboard: to Admin View if it
            // is open, else to the app window last clicked.
            const Window to = admin.open ? admin.window
                              : focusedClient != None && clients.count(focusedClient) ? focusedClient
                              : cells.empty() || cells.front().tiled == None ? stage : cells.front().tiled;
            if (clients.count(to))
                focus(to, static_cast<Time>(event.xclient.data.l[1]));
            else
                XSetInputFocus(dpy, to, RevertToParent, static_cast<Time>(event.xclient.data.l[1]));
            break;
        }
        if (embedMode && event.xclient.window == stage && event.xclient.message_type == aWmProtocols &&
            static_cast<Atom>(event.xclient.data.l[0]) == aWmDeleteWindow) {
            log("the WonderWall window was closed");
            keepRunning = false;
            break;
        }
        if (isFullscreenRequest(event.xclient)) {
            const auto it = clients.find(event.xclient.window);
            if (it != clients.end()) {
                const long action = event.xclient.data.l[0]; // 0 remove, 1 add, 2 toggle
                setFullscreen(it->second, action == 1 || (action == 2 && !it->second.fullscreen));
            }
        }
        break;
    case ButtonPress: {
        const auto client = clients.find(event.xbutton.window);
        if (client == clients.end()) { // not (or no longer) ours: let the click through
            XAllowEvents(dpy, ReplayPointer, CurrentTime);
            break;
        }
        focus(event.xbutton.window, event.xbutton.time);
        if (!client->second.tiled)
            XRaiseWindow(dpy, event.xbutton.window);
        raiseStoy();
        XAllowEvents(dpy, ReplayPointer, CurrentTime);
        break;
    }
    case KeyPress: {
        const KeySym sym = XLookupKeysym(&event.xkey, 0);
        if (sym == XK_F10) {
            // Recovery path: always reachable, even with STOY on.
            openAdmin("F10");
        } else if (sym == XK_F9) {
            setStoy(!stoyOn); // the whole screen, whatever the cells are set to
        } else if (stoyOn) { // the keyboard is WonderWall's now: 0 .. 4 pick the look
            int n = -1;
            if (sym >= XK_0 && sym <= XK_9)
                n = static_cast<int>(sym - XK_0);
            else if (const KeySym pad = XLookupKeysym(&event.xkey, 1); pad >= XK_KP_0 && pad <= XK_KP_9)
                n = static_cast<int>(pad - XK_KP_0);
            if (n >= 0 && n <= ww::image::kMaxStoyLook) { // 5 .. 9: nothing
                stoyStyle = static_cast<ww::image::StoyStyle>(n);
                setStoy(true);
            }
        }
        break;
    }
    default:
        break;
    }
}

std::string helpText()
{
    return ww::cli::programHelp(
        "  --embed                be a window in the desktop (automatic when a desktop such as\n"
        "                         GNOME runs; without one WonderWall is the whole screen)\n"
        "  --log FILE             write the log to FILE (start.sh: wonderwall.log)\n"
        "  --control FIFO         read commands from a named pipe; the state goes to FIFO.status\n",
        "  WONDERWALL_FONT=FILE   the TrueType font for the clock and the news (default: DejaVu\n"
        "                         Sans Mono, or another monospaced font found on the system)\n");
}

void usage()
{
    (void)std::fputs(helpText().c_str(), stderr);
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
    settingsPathInUse = path;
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
    loadedSettings = loaded.settings;
    // Applets need the wall's text size, so the screen: before it is open
    // they wait (main resolves them again once it is).
    ww::resolveApps(&profile, loaded.settings, dpy ? &fs : nullptr, appletsFolder(), screenH);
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
    originalArgv = argv;
    std::string profilePath, settingsPath;
    std::string sendLine; // --send "stoy on"
    bool configCommand = false;
    std::vector<std::string> configArgs;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "config") { // the rest are config words: no X server needed (works over SSH)
            configCommand = true;
            configArgs.assign(argv + i + 1, argv + argc);
            break;
        }
        if (arg == "--profile" && i + 1 < argc) {
            profilePath = argv[++i];
        } else if (arg == "--settings" && i + 1 < argc) {
            settingsPath = argv[++i];
        } else if (arg == "--control" && i + 1 < argc) {
            controlPath = argv[++i];
        } else if (arg == "--log" && i + 1 < argc) {
            std::string error;
            if (!logFile.open(argv[++i], 1u << 20, &error))
                (void)std::fprintf(stderr, "[wonderwall] %s\n", error.c_str());
        } else if (arg == "--scrambled" && i + 1 < argc) {
            startScrambled = true;
            const std::string_view value = argv[++i];
            int look = -1;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), look);
            if (parsed.ec == std::errc() && parsed.ptr == value.data() + value.size() && look >= 0 &&
                look <= ww::image::kMaxStoyLook)
                stoyStyle = static_cast<ww::image::StoyStyle>(look);
        } else if (arg == "--embed") {
            forceEmbed = true;
        } else if (arg == "--send" && i + 1 < argc) {
            sendLine = argv[++i];
        } else if (arg == "--help" || arg == "-h" || (arg == "help" && i == 1)) {
            (void)std::fputs(helpText().c_str(), stdout);
            return 0;
        } else if (arg == "--version") {
            std::printf("WonderWall %s\n", ww::version().c_str());
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    if (!sendLine.empty()) {
        // Queued in PROFILE.commands; the running WonderWall takes it within a
        // second. Needs no X server: works over SSH.
        if (profilePath.empty()) {
            usage();
            return 2;
        }
        const ww::Command command = ww::parseCommand(sendLine);
        if (command.kind == ww::Command::Kind::Invalid) {
            (void)std::fprintf(stderr, "%s\n", command.error.c_str());
            return 2;
        }
        const std::string inbox = profilePath + ".commands";
        FILE *file = ww::openPrivateFile(inbox, true); // this user's own, through no link
        // Queued only if the line reached the file: a failed close (a full
        // disk) can lose it.
        const bool written = file && std::fprintf(file, "%s\n", sendLine.c_str()) >= 0;
        if (!written || std::fclose(file) != 0) {
            if (!written && file)
                (void)std::fclose(file);
            (void)std::fprintf(stderr, "cannot write %s: %s\n", inbox.c_str(), std::strerror(errno));
            return 1;
        }
        std::printf("queued in %s; a running WonderWall picks it up within a second\n", inbox.c_str());
        return 0;
    }
    if (configCommand) {
        if (profilePath.empty()) {
            const bool help = !configArgs.empty() && configArgs[0] == "help";
            (void)std::fputs(ww::cli::usage().c_str(), help ? stdout : stderr);
            return help ? 0 : 2;
        }
        ww::NativeFileSystem fs;
        const ww::cli::Result result = ww::cli::config(
            configArgs, fs, profilePath, settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath);
        (void)std::fputs(result.out.c_str(), stdout);
        (void)std::fputs(result.err.c_str(), stderr);
        return result.exitCode;
    }
    if (profilePath.empty()) {
        usage();
        return 2;
    }
    // Never a black screen: a broken profile falls back to the last good one,
    // or to a safe default, and the status says so.
    profilePathForSave = profilePath;
    loadProfileOrFallback(profilePath);
    // One WonderWall per user and display: a second start would fight the
    // first over the same windows. The lock goes with the process, also
    // after a crash.
    {
        const char *displayEnv = std::getenv("DISPLAY");
        std::string display = displayEnv ? displayEnv : "";
        for (char &ch : display)
            if (ch == '/' || ch == ':')
                ch = '_';
        const char *runtime = std::getenv("XDG_RUNTIME_DIR");
        const std::string lockPath = (runtime && *runtime ? std::string(runtime) : std::string("/tmp")) +
                                     "/wonderwall-" + std::to_string(getuid()) + display + ".lock";
        const int lockFd = ww::openLockFile(lockPath); // ours, not a link or another user's file
        if (lockFd < 0 || flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
            (void)std::fprintf(stderr, "[wonderwall] WonderWall is already running; F10 opens its Admin View, "
                                 "--send and config control it\n");
            return 3;
        }
        // lockFd stays open until the process ends
    }
    (void)std::remove((profilePath + ".commands").c_str()); // stale commands from before this start
    applySettings(settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath);
    {
        ww::NativeFileSystem fs;
        fileWatch.setPaths({profilePath, settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath});
        logoWatch.setPaths({logoPathFor(profilePath)});
        fileWatch.reset(fs);
        logoWatch.reset(fs);
    }

    log("WonderWall %s", ww::version().c_str()); // first, so it is there even if it cannot start
    // A busy X server can refuse a connection for a moment (seen at session
    // start and under load): try again for a few seconds before giving up.
    dpy = XOpenDisplay(nullptr);
    for (int tries = 0; !dpy && getenv("DISPLAY") && tries < 50; ++tries) {
        usleep(100 * 1000);
        dpy = XOpenDisplay(nullptr);
    }
    if (!dpy) {
        log("cannot open display (DISPLAY=%s)", getenv("DISPLAY") ? getenv("DISPLAY") : "not set");
        return 1;
    }
    fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC); // children must not inherit it
    root = desktopRoot = DefaultRootWindow(dpy);
    screenW = DisplayWidth(dpy, DefaultScreen(dpy));
    screenH = DisplayHeight(dpy, DefaultScreen(dpy));

    aNetClientList = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    aWmProtocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    aWmDeleteWindow = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    aWmTakeFocus = XInternAtom(dpy, "WM_TAKE_FOCUS", False);
    aNetWmStateFocused = XInternAtom(dpy, "_NET_WM_STATE_FOCUSED", False);
    aNetWmSyncRequestCounter = XInternAtom(dpy, "_NET_WM_SYNC_REQUEST_COUNTER", False);
    aNetWmFrameDrawn = XInternAtom(dpy, "_NET_WM_FRAME_DRAWN", False);
    aNetWmStateMaxVert = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    aNetWmStateMaxHorz = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    {
        int event = 0, error = 0;
        if (!XQueryExtension(dpy, "SYNC", &syncOpcode, &event, &error))
            syncOpcode = 0;
    }
    aNetWmPid = XInternAtom(dpy, "_NET_WM_PID", False);
    aNetWmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    aNetWmStateFullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    aNetSupported = XInternAtom(dpy, "_NET_SUPPORTED", False);
    aNetSupportingWmCheck = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
    aNetWmName = XInternAtom(dpy, "_NET_WM_NAME", False);
    aUtf8String = XInternAtom(dpy, "UTF8_STRING", False);

    if (!forceEmbed) {
        XSetErrorHandler(startupErrorHandler);
        XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | KeyPressMask);
        XSync(dpy, False);
    }
    embedMode = forceEmbed || otherWmRunning;
    XSetErrorHandler(runtimeErrorHandler);
    // In a Wayland desktop (KDE Plasma, GNOME) WonderWall is an X11 window
    // through Xwayland, and only X11 windows can go into its cells. The
    // apps it starts would otherwise pick Wayland themselves (Chromium,
    // Firefox, Qt/KDE and GTK apps, Electron) and open beside it. Set here,
    // before any app starts, not between fork and exec.
    if (const char *wayland = std::getenv("WAYLAND_DISPLAY"); wayland && *wayland) {
        unsetenv("WAYLAND_DISPLAY");
        setenv("XDG_SESSION_TYPE", "x11", 1);
        setenv("GDK_BACKEND", "x11", 1);
        setenv("QT_QPA_PLATFORM", "xcb", 1);
        setenv("SDL_VIDEODRIVER", "x11", 1);
        setenv("ELECTRON_OZONE_PLATFORM_HINT", "x11", 1);
        unsetenv("MOZ_ENABLE_WAYLAND");
        log("Wayland desktop: the cells' apps are started as X11 apps (through Xwayland)");
    }
    if (embedMode) {
        const std::string wm = forceEmbed ? std::string() : desktopWmName();
        log("%s%s%s: WonderWall runs as one fullscreen window in the desktop and takes the cells' apps into it "
            "(embed mode). Its own login session (install.sh) has the screen to itself.",
            forceEmbed ? "--embed" : "a desktop runs", wm.empty() ? "" : " with ", wm.c_str());
        createStage();
    } else {
        announceEwmh();
        // A kiosk screen never blanks by itself (STOY is the privacy screen).
        XSetScreenSaver(dpy, 0, 0, DontPreferBlanking, DefaultExposures);
    }

    initAdmin();
    loadTextFont();
    chooseAdminText();
    initWall(profilePath);
    { // applets: now that the screen's height gives the wall's text size
        ww::NativeFileSystem fs;
        ww::resolveApps(&profile, loadedSettings, &fs, appletsFolder(), screenH);
    }
    ww::ui::setWallTypography(ww::ui::typographyFor(profile.textSize, screenH), x11Measure); // the built-in tools
    initStoy();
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
        controlFd = open(controlPath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    }

    for (const auto &layoutCell : profile.layout.cells()) {
        Cell cell;
        cell.id = layoutCell.id;
        cells.push_back(cell);
    }
    supervisor = std::make_unique<ww::Supervisor>(profile, backend);
    supervisor->startAll(Clock::now()); // argv from the profile: no shell, no splitting
    updateCellMasks(); // cells scrambled in the profile are covered from the start
    appletFitDue = Clock::now() + std::chrono::milliseconds(1500); // once the cells are up: their wishes
    log("running on %dx%d with %zu cells", screenW, screenH, cells.size());
    if (startScrambled)
        setStoy(true); // restarted after Save while scrambled: still scrambled

    if (profileSource != ww::ProfileSource::Profile)
        openAdmin("the profile could not be used");

    std::string controlBuffer;
    bool &running = keepRunning;
    const int xfd = ConnectionNumber(dpy);
    watchdog = std::make_unique<ww::Watchdog>([](const std::string &message) { log("%s", message.c_str()); });
    while (running) {
        beat("waiting for events");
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
        for (const Fetch &f : fetches) {
            if (f.fd >= 0) {
                FD_SET(f.fd, &fds);
                maxFd = std::max(maxFd, f.fd);
            }
        }
        // timers: forced kill, restart backoff, STOY frames, moving news cells
        // A scramble mask (the whole screen or a cell) moves every 40 ms.
        // Held apps that wait for frame acknowledgements: 60 times a second.
        timeval timeout{0, !frameSync.empty() || glide.on ? 16000 : tickersMoving ? 33000 : stoyOn || !cellMasks.empty() ? 40000 : 250000};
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
        readFetches();
        while (XPending(dpy)) {
            XEvent event;
            XNextEvent(dpy, &event);
            beat("handling an X event");
            handleEvent(event);
        }
        reapChildren(); // built-in apps (the clock) report their stop without a signal
        acknowledgeFrames();
        runTimers();
        stepGlide();
    }

    watchdog.reset(); // shutting down may take its time on purpose
    log("shutting down");
    for (const Fetch &f : fetches)
        kill(f.pid, SIGTERM);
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
    if (restartAfterShutdown) {
        // The same command line; scrambled again if it was (Save from Admin
        // View opened while scrambled, or a changed profile while scrambled).
        std::vector<char *> args;
        for (char **a = originalArgv; *a; ++a) {
            if (std::strcmp(*a, "--scrambled") == 0 && a[1]) {
                ++a;
                continue;
            }
            args.push_back(*a);
        }
        static std::string flag = "--scrambled", look;
        if (stoyOn || stoyBeforeAdmin) {
            look = std::to_string(static_cast<int>(stoyStyle));
            args.push_back(flag.data());
            args.push_back(look.data());
        }
        args.push_back(nullptr);
        execv("/proc/self/exe", args.data());
        (void)std::fprintf(stderr, "[wonderwall] restart failed: %s\n", std::strerror(errno));
        return 1;
    }
    return 0;
}
