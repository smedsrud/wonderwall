// WonderWall for Windows: WonderWall is the shell.
//
// It places real, interactive application windows in grid cells and starts,
// stops and restarts those applications, using only Win32 (no extra
// libraries).
//
// Approach: no cross-process SetParent. Each application stays a top-level
// window; WonderWall removes its frame, positions it in the cell and keeps it
// there by watching window events. Each cell runs in its own Job Object, so
// the whole process tree belongs to the cell and stop kills all of it.
//
// Scope: layout and apps from a WonderWall profile (JSON), STOY privacy mask
// (animated TV static), the wall under the apps (logo.png in empty cells, the
// built-in clock), --log FILE,
// F10 recovery hotkey (F9 toggles STOY for testing), owned windows (dialogs)
// centered in their cell, and a WM_COPYDATA control channel used by tests and
// a future Admin View (`wonderwall --send "stop 2"`).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include "core/applet/applet.h"
#include "core/admin/admin_view.h"
#include "core/cli/config_cli.h"
#include "core/image/image.h"
#include "core/log/log_file.h"
#include "core/storage/profile_store.h"
#include "core/process/command_line.h"
#include "core/profile/profile.h"
#include "core/settings/settings.h"
#include "core/version.h"
#include "core/log/changes.h"
#include "core/log/status.h"
#include "core/log/watchdog.h"
#include "core/supervisor/supervisor.h"
#include "core/feed/hls.h"
#include "core/feed/rss.h"
#include "core/ui/builtin.h"
#include "core/ui/clock.h"
#include "core/ui/globe.h"
#include "core/ui/incidents.h"
#include "core/ui/ticker.h"
#include "core/ui/typography.h"
#include "core/layout/fit.h"
#include "platform/fs/native_file_system.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kControlClass[] = L"WonderWallSpikeControl";
constexpr wchar_t kStoyClass[] = L"WonderWallSpikeStoy";
constexpr wchar_t kWallClass[] = L"WonderWallWall";
constexpr UINT_PTR kTimerStoy = 2;
constexpr UINT_PTR kTimerFrame = 3;             // moving news cells, about 30 frames a second
constexpr UINT_PTR kTimerGlide = 4;             // cells gliding to fit applets' wishes, 60 a second
constexpr wchar_t kNoteClass[] = L"WonderWallNote";
constexpr UINT kMsgFeed = WM_APP + 2;          // lParam = FeedResult*, from a fetch thread
constexpr ULONG_PTR kCopyDataCommand = 0x5757; // "WW"
constexpr UINT kMsgJob = WM_APP + 1;           // wParam = message, lParam = cell index
constexpr UINT_PTR kTimerTick = 1;
constexpr int kHotkeyF10 = 1;
constexpr int kHotkeyF9 = 2;
constexpr UINT kMsgLook = WM_APP + 3;          // wParam = 0 .. 9 (0 .. 4 are looks), from the keyboard hook

// Platform side of a cell. Lifecycle (state, restarts, back-off, crash loop)
// lives in the shared ww::Supervisor.
struct Cell : ww::ui::BuiltinCell { // the built-in tool it shows, if any
    int id = 0;                // layout cell id from the profile
    HANDLE job = nullptr;      // every process of the current instance
    DWORD pid = 0;             // leader while running, else 0
    unsigned generation = 0;   // tags job notifications, so a late one from a
                               // previous instance cannot end the new one
    HWND tiled = nullptr;
    // A caption and edges the app draws itself (Chrome, Edge, Electron) are
    // cut off: the window is placed that much larger and clipped with a
    // window region, so only its content fills the cell.
    RECT crop{};                 // left, top, right, bottom: what is cut off each side
    SIZE cropMeasuredAt{-1, -1}; // window size the crop was measured at
    bool cropRegion = false;     // a region of ours is set on the window
    HWND host = nullptr;         // embed mode: the window in the wall that holds the app window
    int regionSets = 0;          // how often the region had to be set (diagnostics)
    ULONGLONG refusedSince = 0;  // since when the app has not accepted a correction (0: it has)
    bool builtinStopped = false; // a built-in app stopped: reported as an exit on the next tick
};

ww::Profile profile;
ww::ProfileSource profileSource = ww::ProfileSource::Default;
std::string profileProblem;
std::string settingsLine = "settings missing";
ww::Settings loadedSettings;     // the catalog, for Admin View
std::wstring settingsPathInUse;  // where loadedSettings came from
std::unique_ptr<ww::Watchdog> watchdog; // says in the log where the main loop hangs, if it does
void beat(const char *phase)
{
    if (watchdog)
        watchdog->beat(phase);
}
std::wstring profilePathForSave; // where Admin View saves
bool restartAfterShutdown = false;

// Admin View: logic in ww::AdminView (core); painted here with GDI.
constexpr wchar_t kAdminClass[] = L"WonderWallAdminView";
struct AdminUi {
    HWND window = nullptr;
    HFONT font = nullptr;
    ww::ui::FontMetrics metrics;
    std::unique_ptr<ww::AdminView> view;
    bool open = false;
    RECT monitor{};
};
AdminUi admin;
std::vector<Cell> cells;
HWND controlWindow = nullptr;
HWND stoyWindow = nullptr;
bool stoyOn = false;
bool stoyBeforeAdmin = false; // the whole screen was scrambled when Admin View opened: back on when it closes
bool startScrambled = false;  // --scrambled LOOK: after a restart from Save while scrambled
// Experiment (--embed, or WONDERWALL_EMBED=1): each app window becomes a
// child of a host window for its cell inside the wall, instead of a window
// of its own on the desktop. Windows draws no frame, border line, shadow
// or rounded corners on a child window, and a child can never cover more
// than its cell. The wall is then an ordinary window the user can switch
// to and away from.
bool embedMode = false;
std::vector<std::vector<std::uint8_t>> stoyTiles; // B,G,R,255 static, 256 x 256
unsigned stoyFrame = 0;

// The wall: WonderWall's own surface at the bottom of the z-order, under
// every app. Empty cells show logo.png (next to the profile), clock cells
// the built-in clock.
struct WallUi {
    HWND window = nullptr;
    HDC buffer = nullptr;       // what is painted, before it is copied to the window; kept
    HBITMAP bitmap = nullptr;   // its picture, bufferSize big
    HGDIOBJ firstBitmap = nullptr; // what a new DC holds: put back before `bitmap` is deleted
    SIZE bufferSize{};
    ww::image::Rgba logo;
    std::map<std::pair<int, int>, ww::image::Rgba> scaled; // cell size -> composited logo
    std::time_t shown = 0;
};
WallUi wall;

ww::LogFile logFile; // --log FILE
std::string narrow(const std::wstring &wide);
void keepWallInPlace();
void bringWallForward();
HANDLE completionPort = nullptr;
std::wstring statusPath;
RECT area{};               // work area of the primary monitor

void log(const wchar_t *fmt, ...)
{
    wchar_t buffer[1024];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(buffer, _countof(buffer), _TRUNCATE, fmt, args);
    va_end(args);
    std::fwprintf(stderr, L"[wonderwall] %ls\n", buffer);
    std::fflush(stderr);
    logFile.write(narrow(buffer));
}

RECT cellRect(const Cell &cell)
{
    const ww::Rect r = profile.layout.cellRect(
        cell.id, {area.left, area.top, area.right - area.left, area.bottom - area.top});
    return {r.x, r.y, r.x + r.width, r.y + r.height};
}

std::wstring widen(const std::string &utf8)
{
    if (utf8.empty())
        return {};
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                           static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                        out.data(), length);
    return out;
}

int cellOfProcess(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return -1;
    int found = -1;
    for (size_t i = 0; i < cells.size() && found < 0; ++i) {
        BOOL inJob = FALSE;
        if (cells[i].job && IsProcessInJob(process, cells[i].job, &inJob) && inJob)
            found = static_cast<int>(i);
    }
    CloseHandle(process);
    return found;
}

int cellOfWindow(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid ? cellOfProcess(pid) : -1;
}

bool isCandidateTopLevel(HWND hwnd)
{
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd)
        return false;
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    return !(ex & WS_EX_TOOLWINDOW);
}

// Returns true when a style had to be changed (the frame must be recalculated).
bool stripFrame(HWND hwnd)
{
    bool changed = false;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
    if (style & frame) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~frame);
        changed = true;
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR exFrame = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE |
                             WS_EX_WINDOWEDGE | WS_EX_TOPMOST;
    if (ex & exFrame) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~exFrame);
        changed = true;
    }
    return changed;
}

// The caption and edges an app draws in its own client area, found by
// asking the window what lies inward from each edge (WM_NCHITTEST), the way
// Windows itself finds the caption for dragging and the edges for resizing.
// Returns false when the window does not answer.
bool isFrameHit(LRESULT hit)
{
    switch (hit) {
    case HTCAPTION: case HTTOP: case HTTOPLEFT: case HTTOPRIGHT: case HTBORDER:
    case HTLEFT: case HTRIGHT: case HTBOTTOM: case HTBOTTOMLEFT: case HTBOTTOMRIGHT:
    case HTSYSMENU: case HTMINBUTTON: case HTMAXBUTTON: case HTCLOSE: case HTHELP:
        return true;
    default:
        return false;
    }
}

// Pixels from (x, y) in steps of (dx, dy) until the client area: 0 when
// something other than frame comes first (leave the window as it is).
bool measureSide(HWND hwnd, int x, int y, int dx, int dy, int limit, LONG *out)
{
    for (int i = 0; i < limit; ++i, x += dx, y += dy) {
        DWORD_PTR hit = 0;
        const LPARAM point = MAKELPARAM(static_cast<WORD>(static_cast<SHORT>(x)), static_cast<WORD>(static_cast<SHORT>(y)));
        if (!SendMessageTimeoutW(hwnd, WM_NCHITTEST, 0, point, SMTO_ABORTIFHUNG, 50, &hit))
            return false;
        if (static_cast<LRESULT>(hit) == HTCLIENT) {
            *out = i;
            return true;
        }
        if (!isFrameHit(static_cast<LRESULT>(hit)))
            break;
    }
    *out = 0;
    return true;
}

bool measureFrame(HWND hwnd, RECT *crop)
{
    RECT w{};
    GetWindowRect(hwnd, &w);
    const UINT dpi = GetDpiForWindow(hwnd) ? GetDpiForWindow(hwnd) : 96;
    const int captionLimit = std::min<int>(MulDiv(80, static_cast<int>(dpi), 96), (w.bottom - w.top) / 3);
    const int edgeLimit = std::min<int>(MulDiv(16, static_cast<int>(dpi), 96), (w.right - w.left) / 4);
    const int cx = (w.left + w.right) / 2, cy = (w.top + w.bottom) / 2;
    if (!(measureSide(hwnd, cx, w.top, 0, 1, captionLimit, &crop->top) &&
          measureSide(hwnd, w.left, cy, 1, 0, edgeLimit, &crop->left) &&
          measureSide(hwnd, w.right - 1, cy, -1, 0, edgeLimit, &crop->right) &&
          measureSide(hwnd, cx, w.bottom - 1, 0, -1, std::min<int>(edgeLimit, (w.bottom - w.top) / 4), &crop->bottom)))
        return false;
    // Chromium (Chrome, Edge, Electron) leaves a see-through band round its
    // content for the resize edges and shadow, though it reports it as client
    // area: as wide as the system frame. Only while it shows a caption; in
    // fullscreen the content fills the window.
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (crop->top > 0 && std::wcscmp(cls, L"Chrome_WidgetWin_1") == 0) {
        const LONG band = static_cast<LONG>(GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                                            GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi));
        crop->left = std::max(crop->left, band);
        crop->right = std::max(crop->right, band);
        crop->bottom = std::max(crop->bottom, band);
    }
    return true;
}

// Windows 11 rounds the corners of top-level windows and draws a thin line
// round them; in a wall of tiles that shows as frames between the cells.
void squareCorners(HWND hwnd)
{
    constexpr DWORD kCornerPreference = 33, kBorderColor = 34; // DWMWA_* (Windows 11)
    const int doNotRound = 1;                                   // DWMWCP_DONOTROUND
    const COLORREF none = 0xFFFFFFFE;                           // DWMWA_COLOR_NONE
    // Loaded at run time: dwmapi.h brings macros (small) that clash here.
    using SetAttribute = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    static const auto set = reinterpret_cast<SetAttribute>(
        reinterpret_cast<void *>(GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute")));
    if (!set)
        return;
    const HRESULT corners = set(hwnd, kCornerPreference, &doNotRound, sizeof doNotRound);
    const HRESULT border = set(hwnd, kBorderColor, &none, sizeof none);
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    // Diagnostics: Windows may refuse this for another program's window, and
    // a window drawn through DirectComposition may not be clipped by a region.
    log(L"window %p (%ls): square corners %ls, no border line %ls, exstyle %08llx%ls",
        static_cast<void *>(hwnd), cls, SUCCEEDED(corners) ? L"ok" : L"refused",
        SUCCEEDED(border) ? L"ok" : L"refused",
        static_cast<unsigned long long>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)),
        (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) ? L" (DirectComposition)" : L"");
}

// Embed mode -------------------------------------------------------------

constexpr wchar_t kHostClass[] = L"WonderWallHost";
HWND focusedApp = nullptr; // the embedded window that last had the keyboard

// Keyboard focus: a child window gets no activation of its own, so the
// click that lands in it (seen here through WM_PARENTNOTIFY and
// WM_MOUSEACTIVATE) gives it the focus, and the wall hands the focus back
// to it whenever the wall is activated again (Alt+Tab, a click).
void focusAppIn(HWND host)
{
    for (auto &cell : cells)
        if (cell.host == host && cell.tiled && IsWindow(cell.tiled)) {
            focusedApp = cell.tiled;
            SetFocus(cell.tiled);
        }
}

LRESULT CALLBACK hostProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_PARENTNOTIFY:
        if (LOWORD(wparam) == WM_LBUTTONDOWN || LOWORD(wparam) == WM_RBUTTONDOWN || LOWORD(wparam) == WM_MBUTTONDOWN)
            focusAppIn(hwnd);
        return 0;
    case WM_MOUSEACTIVATE:
        focusAppIn(hwnd);
        return MA_ACTIVATE;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

// The host for a cell: a child of the wall exactly over the cell. It clips
// the app window, so a caption or band outside the cell is simply not seen.
HWND hostFor(Cell &cell, const RECT &screen)
{
    POINT origin{screen.left, screen.top};
    ScreenToClient(wall.window, &origin);
    const int w = screen.right - screen.left, h = screen.bottom - screen.top;
    if (!cell.host) {
        cell.host = CreateWindowExW(0, kHostClass, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, origin.x,
                                    origin.y, w, h, wall.window, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    RECT now{};
    GetWindowRect(cell.host, &now);
    if (!EqualRect(&now, &screen) || !IsWindowVisible(cell.host))
        SetWindowPos(cell.host, nullptr, origin.x, origin.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return cell.host;
}

void embedWindow(Cell &cell, HWND hwnd)
{
    beat("embedding a window in its cell");
    const RECT r = cellRect(cell);
    const HWND host = hostFor(cell, r);
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style = (style & ~(WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU)) | WS_CHILD;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    if (!SetParent(hwnd, host))
        log(L"cell %d: could not embed window %p (%lu)", cell.id, static_cast<void *>(hwnd), GetLastError());
}

void placeEmbedded(Cell &cell, HWND hwnd, const RECT &r, const RECT &target, const RECT &now)
{
    const HWND host = hostFor(cell, r);
    if (GetParent(hwnd) != host) // the app took its window back
        embedWindow(cell, hwnd);
    if (!EqualRect(&now, &target)) {
        // In the host's own coordinates: the cell's corner is 0,0.
        SetWindowPos(hwnd, nullptr, target.left - r.left, target.top - r.top, target.right - target.left,
                     target.bottom - target.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        RECT after{};
        GetWindowRect(hwnd, &after);
        static ULONGLONG lastLog = 0;
        if (GetTickCount64() - lastLog > 2000) {
            lastLog = GetTickCount64();
            log(L"cell %d: embedded window %p was at %ld,%ld %ldx%ld, moved back to %ld,%ld %ldx%ld%ls", cell.id,
                static_cast<void *>(hwnd), now.left, now.top, now.right - now.left, now.bottom - now.top,
                target.left, target.top, target.right - target.left, target.bottom - target.top,
                EqualRect(&after, &target) ? L"" : L" - REFUSED by the app (still clipped to its cell)");
        }
        if (after.right - after.left != cell.cropMeasuredAt.cx || after.bottom - after.top != cell.cropMeasuredAt.cy)
            cell.cropMeasuredAt = {-1, -1};
    }
}

// On the way out the windows go back to the desktop, so the apps can close
// normally (a child of a destroyed window is destroyed with it).
void releaseEmbedded()
{
    for (auto &cell : cells) {
        if (cell.tiled && IsWindow(cell.tiled) && GetParent(cell.tiled) == cell.host) {
            const LONG_PTR style = GetWindowLongPtrW(cell.tiled, GWL_STYLE);
            SetWindowLongPtrW(cell.tiled, GWL_STYLE, (style & ~WS_CHILD) | WS_POPUP);
            SetParent(cell.tiled, nullptr);
        }
    }
}

void placeTiled(Cell &cell)
{
    beat("placing a window in its cell");
    HWND hwnd = cell.tiled;
    if (!IsWindow(hwnd))
        return;
    if (IsZoomed(hwnd) || IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE); // the cell is the only allowed size
    stripFrame(hwnd);
    const RECT r = cellRect(cell);
    const int width = r.right - r.left;
    const int height = r.bottom - r.top;
    RECT now{};
    GetWindowRect(hwnd, &now);
    // A new size (a new window, fullscreen on or off) can show or hide the frame.
    if (now.right - now.left != cell.cropMeasuredAt.cx || now.bottom - now.top != cell.cropMeasuredAt.cy) {
        RECT measured{};
        if (measureFrame(hwnd, &measured)) {
            if (!EqualRect(&measured, &cell.crop)) {
                log(L"cell %d: cutting off the frame drawn by the app: top %ld, left %ld, right %ld, bottom %ld px",
                    cell.id, measured.top, measured.left, measured.right, measured.bottom);
            }
            cell.crop = measured;
            cell.cropMeasuredAt = {now.right - now.left, now.bottom - now.top};
        }
    }
    const RECT &c = cell.crop;
    const RECT target{r.left - c.left, r.top - c.top, r.right + c.right, r.bottom + c.bottom};
    if (embedMode) {
        placeEmbedded(cell, hwnd, r, target, now);
        return;
    }
    // The region first: only the cell is shown. The app may drop it when it
    // resizes itself, so it is checked on every pass.
    if (c.left || c.top || c.right || c.bottom) {
        RECT box{};
        const int kind = GetWindowRgnBox(hwnd, &box);
        const RECT want{c.left, c.top, c.left + width, c.top + height};
        if (kind != SIMPLEREGION || !EqualRect(&box, &want)) {
            const int set = SetWindowRgn(hwnd, CreateRectRgn(want.left, want.top, want.right, want.bottom), TRUE);
            cell.cropRegion = true;
            // Diagnostics: an app that keeps dropping the region shows its frame.
            ++cell.regionSets;
            if (cell.regionSets == 1 || cell.regionSets % 50 == 0)
                log(L"cell %d: clipping the window to its cell (%ls, %d time(s) so far)", cell.id,
                    set ? L"ok" : L"refused", cell.regionSets);
        }
    } else if (cell.cropRegion) {
        SetWindowRgn(hwnd, nullptr, TRUE);
        cell.cropRegion = false;
    }
    if (!EqualRect(&now, &target) || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, target.left, target.top, target.right - target.left,
                     target.bottom - target.top, SWP_NOACTIVATE | SWP_FRAMECHANGED);
        RECT after{};
        GetWindowRect(hwnd, &after);
        const bool held = EqualRect(&after, &target) != FALSE;
        // Diagnostics for windows that leave their cell (e.g. browser
        // fullscreen): what the app asked for and whether the correction held.
        static ULONGLONG lastLog = 0;
        if (GetTickCount64() - lastLog > 2000) {
            lastLog = GetTickCount64();
            log(L"cell %d: window %p was at %ld,%ld %ldx%ld (style %08llx), moved back to %ld,%ld %ldx%ld%ls",
                cell.id, static_cast<void *>(hwnd), now.left, now.top, now.right - now.left, now.bottom - now.top,
                static_cast<unsigned long long>(GetWindowLongPtrW(hwnd, GWL_STYLE)), target.left, target.top,
                target.right - target.left, target.bottom - target.top, held ? L"" : L" - REFUSED by the app");
        }
        // A browser in fullscreen sometimes insists on the whole screen. When
        // it has refused for 0.5 s it is sent Esc: the video leaves
        // fullscreen and stays in its cell, rather than covering the wall.
        if (held)
            cell.refusedSince = 0;
        else if (!cell.refusedSince)
            cell.refusedSince = GetTickCount64();
        if (cell.refusedSince && GetTickCount64() - cell.refusedSince > 500) {
            cell.refusedSince = 0;
            log(L"cell %d: the app keeps covering more than its cell; sending Esc to leave fullscreen", cell.id);
            PostMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
            PostMessageW(hwnd, WM_KEYUP, VK_ESCAPE, 0xC0010001);
        }
        // The new size may show or hide the frame: measure again.
        if (after.right - after.left != cell.cropMeasuredAt.cx || after.bottom - after.top != cell.cropMeasuredAt.cy)
            cell.cropMeasuredAt = {-1, -1};
    } else {
        cell.refusedSince = 0;
    }
}

// Clicking one cell brings the whole wall forward, not that window alone:
// the other cell windows go straight under it, the wall under them.
void raiseCells(HWND front)
{
    if (embedMode)
        return; // the cells are inside the wall
    HWND after = front ? front : HWND_TOP;
    for (auto &cell : cells) {
        if (!cell.tiled || cell.tiled == front || !IsWindowVisible(cell.tiled))
            continue;
        SetWindowPos(cell.tiled, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        after = cell.tiled;
    }
    keepWallInPlace();
}

void placeFloating(HWND hwnd, const Cell &cell)
{
    const RECT c = cellRect(cell);
    RECT w{};
    GetWindowRect(hwnd, &w);
    const LONG width = std::min(w.right - w.left, c.right - c.left);
    const LONG height = std::min(w.bottom - w.top, c.bottom - c.top);
    const LONG x = c.left + (c.right - c.left - width) / 2;
    const LONG y = c.top + (c.bottom - c.top - height) / 2;
    if (w.left != x || w.top != y || w.right - w.left != width || w.bottom - w.top != height)
        SetWindowPos(hwnd, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
}

// Foreign windows above STOY lose their topmost flag. A window that keeps
// re-asserting topmost can still flicker above for a moment; the complete
// answer on Windows is the UIAccess z-order band (signed binary in Program
// Files), which belongs to the kiosk installation.
BOOL CALLBACK demoteAboveStoy(HWND hwnd, LPARAM)
{
    if (hwnd == stoyWindow)
        return FALSE; // everything after this is below STOY already
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() && IsWindowVisible(hwnd) &&
        (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return TRUE;
}

// A scramble mask: the whole screen (F9, stoyWindow) or one cell scrambled in
// the profile. Each shows its own look made for its own size: TV static, a
// picture from scramble-vN.png (or a built-in broken screen), or the text
// crawl. Cell masks are there all the time, above the apps and below Admin
// View; the whole-screen mask covers everything.
struct Mask {
    HWND window = nullptr;
    ww::image::StoyStyle look{};
    std::vector<std::uint8_t> picture; // B,G,R,255 at the window's size: a picture, or the crawl's frame
    int w = 0, h = 0;
};
Mask screenMask;
std::vector<Mask> cellMasks;

void raiseStoy()
{
    if (admin.open) {
        // Admin View first, then the cell masks straight below it. Raising a
        // mask to the very top and Admin View back over it made Admin View
        // flicker on every raise while a cell was scrambled.
        SetWindowPos(admin.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        HWND below = admin.window;
        for (const Mask &m : cellMasks) {
            SetWindowPos(m.window, below, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            below = m.window;
        }
        return; // STOY is always off while Admin View is open
    }
    for (const Mask &m : cellMasks)
        SetWindowPos(m.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (stoyOn) {
        EnumWindows(demoteAboveStoy, 0); // top to bottom, stops at STOY
        SetWindowPos(stoyWindow, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

HHOOK stoyKeyboardHook = nullptr;

// While STOY is on, no keystroke may reach the hidden applications. A
// low-level hook swallows everything except F9/F10, which WonderWall's own
// hotkeys handle (Ctrl+Alt+Del is handled by Windows and cannot be blocked).
LRESULT CALLBACK stoyKeyboardProc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HC_ACTION) {
        const auto *key = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lparam);
        const DWORD vk = key->vkCode;
        const bool down = wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN;
        if (down && vk >= '0' && vk <= '9')
            PostMessageW(controlWindow, kMsgLook, vk - '0', 0); // 0 .. 4 pick the look (5 .. 9: nothing)
        else if (down && vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
            PostMessageW(controlWindow, kMsgLook, vk - VK_NUMPAD0, 0);
        if (vk != VK_F9 && vk != VK_F10)
            return 1;
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

ww::image::StoyStyle stoyStyle = ww::image::StoyStyle::Static; // "stoy on v1" changes it

void planMask(Mask &m);      // the look, made for the mask's size
void crawlFrameFor(Mask &m); // v4: the next frame

// Static and the crawl move: one timer for every mask, 25 ticks a second.
void updateStoyTimer()
{
    const auto moving = [](const Mask &m) { return m.look == ww::image::StoyStyle::Static || m.look == ww::image::StoyStyle::Crawl; };
    if ((stoyOn && moving(screenMask)) || std::any_of(cellMasks.begin(), cellMasks.end(), moving))
        SetTimer(controlWindow, kTimerStoy, 40, nullptr);
    else
        KillTimer(controlWindow, kTimerStoy);
}

void releaseStoyMemory(); // below, with the crawl's text

// F9: the whole screen, whatever the cells are set to.
void setStoy(bool on)
{
    stoyOn = on;
    if (on && !stoyKeyboardHook)
        stoyKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, stoyKeyboardProc, GetModuleHandleW(nullptr), 0);
    if (!on && stoyKeyboardHook) {
        UnhookWindowsHookEx(stoyKeyboardHook);
        stoyKeyboardHook = nullptr;
    }
    if (on) {
        const HMONITOR monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        GetMonitorInfoW(monitor, &info);
        const RECT m = info.rcMonitor;
        screenMask.window = stoyWindow;
        screenMask.look = stoyStyle;
        screenMask.w = m.right - m.left;
        screenMask.h = m.bottom - m.top;
        planMask(screenMask);
        SetWindowPos(stoyWindow, HWND_TOPMOST, m.left, m.top, screenMask.w, screenMask.h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(stoyWindow, nullptr, FALSE);
        log(L"scramble on %ls", widen(ww::image::stoyStyleName(stoyStyle)).c_str());
    } else {
        ShowWindow(stoyWindow, SW_HIDE);
        std::vector<std::uint8_t>().swap(screenMask.picture); // clear() would keep the memory
        releaseStoyMemory();
        log(L"scramble off");
    }
    updateStoyTimer();
}

// Cells scrambled in the profile (Admin View: "Scramble", then
// Save; or config scramble CELL LOOK): made at start, and again after Save.
void updateCellMasks()
{
    for (const Mask &m : cellMasks)
        DestroyWindow(m.window);
    cellMasks.clear();
    const auto rects = profile.layout.cellRects({0, 0, area.right - area.left, area.bottom - area.top});
    std::wstring list;
    for (std::size_t i = 0; i < rects.size(); ++i) {
        const ww::LayoutCell &cell = profile.layout.cells()[i];
        Mask m;
        if (cell.scramble.empty() || !ww::image::parseStoyStyle(cell.scramble, &m.look))
            continue;
        const ww::Rect &r = rects[i];
        m.w = std::max(1, r.width);
        m.h = std::max(1, r.height);
        m.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kStoyClass, L"WonderWall scramble cell",
                                   WS_POPUP, area.left + r.x, area.top + r.y, m.w, m.h, nullptr, nullptr,
                                   GetModuleHandleW(nullptr), nullptr);
        if (!m.window)
            continue;
        planMask(m);
        cellMasks.push_back(std::move(m));
        ShowWindow(cellMasks.back().window, SW_SHOWNOACTIVATE);
        list += (list.empty() ? L"" : L", ") + std::to_wstring(cell.id) + L" (" + widen(cell.scramble) + L")";
    }
    raiseStoy();
    updateStoyTimer();
    releaseStoyMemory(); // the masks that went away
    if (!list.empty())
        log(L"scrambled cells: %ls", list.c_str());
}

// Decide what a newly shown or moved top-level window is.
void handleWindow(HWND hwnd)
{
    if (embedMode) { // an embedded window is no longer top-level: recognise it first
        for (auto &cell : cells)
            if (cell.tiled == hwnd) {
                placeTiled(cell);
                return;
            }
    }
    if (hwnd == stoyWindow || hwnd == controlWindow || hwnd == wall.window || !isCandidateTopLevel(hwnd))
        return;
    const int index = cellOfWindow(hwnd);
    if (index < 0)
        return; // not ours: foreign windows are left alone for now
    Cell &cell = cells[index];
    if (cell.tiled && !IsWindow(cell.tiled))
        cell.tiled = nullptr;

    const HWND owner = GetWindow(hwnd, GW_OWNER);
    if (hwnd == cell.tiled) {
        placeTiled(cell);
    } else if (!cell.tiled && !owner) {
        cell.tiled = hwnd;
        cell.crop = {};
        cell.cropMeasuredAt = {-1, -1};
        cell.cropRegion = false;
        cell.refusedSince = 0;
        cell.regionSets = 0;
        if (embedMode) {
            embedWindow(cell, hwnd);
            if (!focusedApp || !IsWindow(focusedApp))
                focusedApp = hwnd;
        } else
            squareCorners(hwnd);
        log(L"cell %d: tiled window %p%ls", cell.id, static_cast<void *>(hwnd), embedMode ? L" (embedded)" : L"");
        placeTiled(cell);
    } else {
        placeFloating(hwnd, cell); // dialogs and extra windows stay in the cell
    }
    raiseStoy();
}

void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                         DWORD, DWORD)
{
    if (!hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF)
        return;
    // Any window appearing or restacking itself, ours or not (notifications,
    // popups, other topmost windows), puts STOY back on top.
    if (stoyOn && (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_REORDER ||
                   event == EVENT_SYSTEM_FOREGROUND))
        raiseStoy();
    if (event == EVENT_OBJECT_REORDER)
        return;
    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
        for (auto &cell : cells) {
            if (cell.tiled == hwnd && (event == EVENT_OBJECT_DESTROY || !IsWindowVisible(hwnd))) {
                cell.tiled = nullptr;
                if (cell.host)
                    ShowWindow(cell.host, SW_HIDE);
                cell.crop = {};
                cell.cropMeasuredAt = {-1, -1};
                cell.cropRegion = false;
            }
        }
        return;
    }
    if (event == EVENT_SYSTEM_FOREGROUND) {
        const int index = cellOfWindow(hwnd);
        if (index >= 0)
            raiseCells(cells[static_cast<size_t>(index)].tiled == hwnd ? hwnd : nullptr);
        raiseStoy();
        return;
    }
    handleWindow(hwnd);
}

BOOL CALLBACK closeJobWindows(HWND hwnd, LPARAM lparam)
{
    const int index = static_cast<int>(lparam);
    if (IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER) && cellOfWindow(hwnd) == index)
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return TRUE;
}

std::string narrow(const std::wstring &wide)
{
    if (wide.empty())
        return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), length,
                        nullptr, nullptr);
    return out;
}

std::string systemMessage(DWORD code)
{
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<wchar_t *>(&text), 0, nullptr);
    std::wstring message = text ? text : L"unknown error";
    LocalFree(text);
    while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r'))
        message.pop_back();
    return narrow(message) + " (" + std::to_string(code) + ")";
}

Cell *findCell(int id, int *index = nullptr)
{
    for (size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].id == id) {
            if (index)
                *index = static_cast<int>(i);
            return &cells[i];
        }
    }
    return nullptr;
}

constexpr ULONG_PTR jobKey(int index, unsigned generation)
{
    return (static_cast<ULONG_PTR>(generation) << 16) | static_cast<ULONG_PTR>(index & 0xFFFF);
}

bool stopBuiltin(Cell &cell)
{
    if (!cell.showsBuiltin())
        return false;
    cell.clearBuiltin();
    cell.builtinStopped = true;
    if (wall.window)
        InvalidateRect(wall.window, nullptr, FALSE);
    return true;
}

// News feeds. http(s) is fetched with WinHTTP (part of Windows) on a short-
// lived thread, which posts the result back to the control window; file:// is
// read directly. Results go to the fetcher (a cell's ticker, Admin View's
// stream test) if it is still there.
struct FeedResult {
    std::weak_ptr<ww::feed::Fetcher> source;
    std::string url;
    std::string keepTo; // see feed::redirectAllowed
    bool ok = false;
    std::string body;
    std::string error;
};
constexpr std::size_t kMaxFeedBytes = 8u << 20;

// The ticker's clock: seconds since WonderWall started (steady).
double wallSeconds()
{
    static const auto start = ww::Clock::now();
    return std::chrono::duration<double>(ww::Clock::now() - start).count();
}

// One request, no redirect followed: `redirect` says where one leads.
std::string winHttpGetOnce(const std::wstring &url, ww::Clock::time_point deadline, std::string *body, std::string *redirect)
{
    const auto left = [&] { // milliseconds, at least 1: 0 would be no limit
        return static_cast<int>(std::max<long long>(
            1, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - ww::Clock::now()).count()));
    };
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    wchar_t host[256] = {}, path[4096] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 4096;
    wchar_t extra[4096] = {};
    parts.lpszExtraInfo = extra; // the ?query
    parts.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
        return "not a web address";
    if (parts.nScheme != INTERNET_SCHEME_HTTPS && parts.nScheme != INTERNET_SCHEME_HTTP)
        return "not a web address";
    std::string error;
    HINTERNET session = WinHttpOpen(L"WonderWall", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    const bool asIs = session && WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    HINTERNET connection = asIs ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
    const std::wstring object = std::wstring(path) + extra;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", object.c_str(), nullptr,
                                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
    if (request)
        WinHttpSetTimeouts(request, left(), left(), left(), left());
    DWORD status = 0, size = sizeof status;
    if (!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        const DWORD code = GetLastError();
        error = code == ERROR_WINHTTP_TIMEOUT ? "timed out"
                : code == ERROR_WINHTTP_NAME_NOT_RESOLVED ? "cannot find the server"
                : code == ERROR_WINHTTP_CANNOT_CONNECT ? "cannot connect to the server"
                : code == ERROR_WINHTTP_SECURE_FAILURE ? "secure connection failed"
                : "WinHTTP error " + std::to_string(code);
    } else if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
               status >= 400) {
        error = "the server answered " + std::to_string(status);
    } else if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        wchar_t location[4096] = {};
        DWORD bytes = sizeof location;
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &bytes,
                                WINHTTP_NO_HEADER_INDEX))
            *redirect = ww::hls::resolve(narrow(url), narrow(location));
        else
            error = "the server answered " + std::to_string(status);
    } else {
        char chunk[65536];
        while (true) {
            // What has come so far, not a full chunk: a server that sends a
            // byte now and then must not keep the fetch past its time.
            if (ww::Clock::now() >= deadline) {
                error = "timed out";
                break;
            }
            DWORD timeout = static_cast<DWORD>(left()), ready = 0, got = 0;
            WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof timeout);
            if (!WinHttpQueryDataAvailable(request, &ready)) {
                error = GetLastError() == ERROR_WINHTTP_TIMEOUT ? "timed out" : "the answer was cut off";
                break;
            }
            if (ready == 0)
                break; // all of it
            if (!WinHttpReadData(request, chunk, std::min(ready, static_cast<DWORD>(sizeof chunk)), &got) || got == 0) {
                error = "the answer was cut off";
                break;
            }
            if (body->size() + got > kMaxFeedBytes) { // stop: a server must not keep the fetch going
                error = "the answer is too large";
                break;
            }
            body->append(chunk, got);
        }
        if (!error.empty())
            body->clear();
    }
    if (request)
        WinHttpCloseHandle(request);
    if (connection)
        WinHttpCloseHandle(connection);
    if (session)
        WinHttpCloseHandle(session);
    return error;
}

// WonderWall follows redirects itself: where one leads is the server's choice.
std::string winHttpGet(std::string url, const std::string &keepTo, std::string *body)
{
    const auto deadline = ww::Clock::now() + std::chrono::seconds(ww::feed::kFetchSeconds);
    for (int redirects = 0; redirects <= ww::feed::kMaxRedirects; ++redirects) {
        std::string to;
        const std::string error = winHttpGetOnce(widen(url), deadline, body, &to);
        if (!error.empty() || to.empty())
            return error;
        if (!ww::feed::redirectAllowed(keepTo, url, to))
            return "it was redirected to an address that is not allowed";
        url = std::move(to);
    }
    return "too many redirects";
}

DWORD WINAPI fetchThread(void *param)
{
    std::unique_ptr<FeedResult> result(static_cast<FeedResult *>(param));
    result->error = winHttpGet(result->url, result->keepTo, &result->body);
    result->ok = result->error.empty();
    // Handed on to deliverFeed; if the post fails (WonderWall is shutting
    // down) it stays here and is freed.
    if (PostMessageW(controlWindow, kMsgFeed, 0, reinterpret_cast<LPARAM>(result.get())))
        result.release();
    return 0;
}

// What was fetched changes the wall (news) or Admin View (the stream test).
void redrawAfterFetch()
{
    if (wall.window)
        InvalidateRect(wall.window, nullptr, FALSE);
    if (admin.open && admin.window)
        InvalidateRect(admin.window, nullptr, FALSE);
}

void deliverFeed(FeedResult *result)
{
    std::unique_ptr<FeedResult> owned(result);
    if (auto source = result->source.lock()) {
        source->deliver(result->url, result->ok, result->body, result->error, wallSeconds());
        log(L"%ls %ls: %ls", widen(source->what()).c_str(), widen(result->url).c_str(), result->ok ? L"fetched" : widen(result->error).c_str());
        redrawAfterFetch();
    }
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
            redrawAfterFetch();
            continue;
        }
        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
            fetcher->deliver(url, false, "", "not a web address", now);
            redrawAfterFetch();
            continue;
        }
        auto result = std::make_unique<FeedResult>();
        result->source = fetcher;
        result->url = url;
        result->keepTo = fetcher->keepTo(url);
        if (HANDLE thread = CreateThread(nullptr, 0, fetchThread, result.get(), 0, nullptr)) {
            result.release(); // the thread owns it now
            CloseHandle(thread);
        } else {
            fetcher->deliver(url, false, "", "cannot start a fetch thread", now);
        }
    }
}

void startFetches()
{
    for (Cell &cell : cells)
        fetchFor(cell.ticker);
    if (admin.open && admin.view) // Edit sources' stream test
        fetchFor(admin.view->fetcher(wallSeconds()));
}


// A bare program name ("chrome.exe") is found the way Win+R finds it: on
// PATH, or else in the App Paths registry, where browsers register
// themselves whether they are installed per machine or per user. So a
// catalog can say "chrome.exe" instead of one of its three install paths.
std::string resolveProgram(const std::string &program)
{
    if (program.empty() || program.find_first_of("\\/:") != std::string::npos)
        return program;
    const std::wstring name = widen(program);
    wchar_t found[MAX_PATH] = {};
    if (SearchPathW(nullptr, name.c_str(), L".exe", MAX_PATH, found, nullptr) > 0)
        return program;
    const std::wstring key = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + name +
                             (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0 ? L"" : L".exe");
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t path[MAX_PATH] = {};
        DWORD size = sizeof path;
        if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, path, &size) !=
            ERROR_SUCCESS)
            continue;
        std::wstring value = path;
        if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"')
            value = value.substr(1, value.size() - 2);
        if (!value.empty() && GetFileAttributesW(value.c_str()) != INVALID_FILE_ATTRIBUTES)
            return narrow(value);
    }
    return program;
}

class Win32Backend final : public ww::ProcessBackend
{
public:
    bool start(int cellId, const std::vector<std::string> &argv, std::string *error) override
    {
        int index = 0;
        Cell *cell = findCell(cellId, &index);
        if (!cell)
            return false;
        if (ww::ui::isIncidentsCommand(argv)) { // drawn on the wall, no process
            cell->incidents = true;
            cell->builtinStopped = false;
            if (wall.window)
                InvalidateRect(wall.window, nullptr, FALSE);
            log(L"cell %d: showing the days without incidents (none)", cellId);
            return true;
        }
        if (ww::ui::isClockCommand(argv)) { // drawn on the wall, no process
            cell->clock = true;
            cell->clockTenths = ww::ui::clockShowsTenths(argv);
            if (cell->clockTenths)
                SetTimer(controlWindow, kTimerFrame, 33, nullptr); // the tenths run
            cell->builtinStopped = false;
            if (wall.window)
                InvalidateRect(wall.window, nullptr, FALSE);
            log(L"cell %d: showing the clock", cellId);
            return true;
        }
        if (ww::ui::isCountdownCommand(argv)) { // drawn on the wall, no process
            std::time_t target = 0;
            if (!ww::ui::parseCountdownTarget(argv[1], std::time(nullptr), &target, error))
                return false;
            cell->countdown = true;
            cell->countdownTarget = static_cast<double>(target);
            cell->countdownWindow = std::clamp(cell->countdownTarget - ww::ui::epochSeconds(), 0.0, 3600.0);
            cell->builtinStopped = false;
            if (wall.window)
                InvalidateRect(wall.window, nullptr, FALSE);
            SetTimer(controlWindow, kTimerFrame, 33, nullptr); // the hundredths run
            log(L"cell %d: counting down to %hs", cellId, ww::ui::countdownTargetLabel(target).c_str());
            return true;
        }
        if (ww::ui::isGlobeCommand(argv)) { // drawn on the wall; pins.json read on the tick
            const std::string profilePath = narrow(profilePathForSave);
            const auto slash = profilePath.find_last_of("\\/");
            cell->globe = std::make_shared<ww::ui::GlobeSource>(
                argv, slash == std::string::npos ? std::string() : profilePath.substr(0, slash + 1));
            cell->builtinStopped = false;
            if (wall.window)
                InvalidateRect(wall.window, nullptr, FALSE);
            SetTimer(controlWindow, kTimerFrame, 33, nullptr);
            log(L"cell %d: showing the globe (pins: %ls)", cellId, widen(cell->globe->pinsPath()).c_str());
            return true;
        }
        if (ww::ui::isTickerCommand(argv)) { // drawn on the wall; feeds fetched by WinHTTP
            cell->ticker = std::make_shared<ww::ui::TickerSource>(ww::ui::tickerUrls(argv));
            cell->builtinStopped = false;
            if (wall.window)
                InvalidateRect(wall.window, nullptr, FALSE);
            SetTimer(controlWindow, kTimerFrame, 33, nullptr);
            log(L"cell %d: showing the news from %d feed(s)", cellId, static_cast<int>(argv.size()) - 1);
            return true;
        }
        if (cell->job)
            CloseHandle(cell->job);
        ++cell->generation;
        cell->job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        // If WonderWall dies, Windows kills every application it started.
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(cell->job, JobObjectExtendedLimitInformation, &limits,
                                sizeof limits);
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT port{};
        port.CompletionKey = reinterpret_cast<PVOID>(jobKey(index, cell->generation));
        port.CompletionPort = completionPort;
        SetInformationJobObject(cell->job, JobObjectAssociateCompletionPortInformation, &port,
                                sizeof port);

        // argv from the profile, quoted exactly for CommandLineToArgvW.
        std::vector<std::string> resolved = argv;
        resolved[0] = resolveProgram(argv[0]);
        if (resolved[0] != argv[0])
            log(L"cell %d: %ls is %ls", cellId, widen(argv[0]).c_str(), widen(resolved[0]).c_str());
        std::wstring commandLine = widen(ww::windowsCommandLine(resolved));
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION info{};
        // Start suspended and join the job before the first instruction runs,
        // so no child process can be created outside the job.
        if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup,
                            &info)) {
            *error = argv[0] + ": " + systemMessage(GetLastError());
            log(L"cell %d: cannot start: %ls", cellId, widen(*error).c_str());
            CloseHandle(cell->job);
            cell->job = nullptr;
            return false;
        }
        AssignProcessToJobObject(cell->job, info.hProcess);
        ResumeThread(info.hThread);
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
        cell->pid = info.dwProcessId;
        log(L"cell %d: started pid %lu (%ls)", cellId, cell->pid, commandLine.c_str());
        return true;
    }

    void requestStop(int cellId) override
    {
        int index = 0;
        if (Cell *cell = findCell(cellId, &index)) {
            if (stopBuiltin(*cell))
                return;
            EnumWindows(closeJobWindows, index); // polite: WM_CLOSE to its windows
            if (embedMode && cell->tiled && IsWindow(cell->tiled))
                PostMessageW(cell->tiled, WM_CLOSE, 0, 0); // a child: EnumWindows does not see it
            log(L"cell %d: stopping", cellId);
        }
    }

    void forceStop(int cellId) override
    {
        if (Cell *cell = findCell(cellId); cell && stopBuiltin(*cell))
            return;
        if (Cell *cell = findCell(cellId); cell && cell->job) {
            TerminateJobObject(cell->job, 1);
            log(L"cell %d: forced termination", cellId);
        }
    }
};

Win32Backend backend;
std::unique_ptr<ww::Supervisor> supervisor;

// Runs on its own thread; forwards job notifications to the UI thread.
DWORD WINAPI jobThread(LPVOID)
{
    DWORD message = 0;
    ULONG_PTR key = 0;
    LPOVERLAPPED overlapped = nullptr;
    while (GetQueuedCompletionStatus(completionPort, &message, &key, &overlapped, INFINITE)) {
        if (key == static_cast<ULONG_PTR>(-1))
            break;
        PostMessageW(controlWindow, kMsgJob, message, static_cast<LPARAM>(key));
    }
    return 0;
}

void onJobMessage(DWORD message, ULONG_PTR key)
{
    const int index = static_cast<int>(key & 0xFFFF);
    if (index < 0 || index >= static_cast<int>(cells.size()))
        return;
    Cell &cell = cells[static_cast<size_t>(index)];
    // The cell ends when its last process ends, not when the leader ends:
    // launchers (cmd /c start, updaters) exit while the real app keeps running.
    if (message != JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO || (key >> 16) != cell.generation ||
        cell.pid == 0)
        return;
    log(L"cell %d: all processes exited", cell.id);
    cell.pid = 0;
    cell.tiled = nullptr;
    supervisor->onExited(cell.id, ww::Clock::now());
}

std::wstring defaultSettingsPath(const std::wstring &profilePath)
{
    const auto slash = profilePath.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring() : profilePath.substr(0, slash + 1)) +
           L"settings.json";
}

// Resolve catalog apps and enforce the allowlist; must run before the
// supervisor is created.
// apps/ next to settings.json, the allowlist: the HTML applets (core/applet/applet.h).
std::string appletsFolder()
{
    std::error_code ec;
    const std::filesystem::path absolute = std::filesystem::absolute(settingsPathInUse, ec);
    const std::u8string utf8 = (ec ? std::filesystem::path(settingsPathInUse) : absolute).u8string();
    return ww::appletsFolderFor(std::string(utf8.begin(), utf8.end()));
}

void applySettings(const std::wstring &path)
{
    settingsPathInUse = path;
    ww::NativeFileSystem fs;
    const ww::LoadedSettings loaded = ww::loadSettings(fs, narrow(path));
    if (!loaded.problem.empty()) {
        log(L"settings: %ls (failing closed: nothing outside the catalog starts)",
            widen(loaded.problem).c_str());
        settingsLine = "settings broken error=\"" + ww::quoteFree(loaded.problem) + "\"";
    } else if (loaded.found) {
        settingsLine = "settings ok apps=" + std::to_string(loaded.settings.apps.size()) +
                       (loaded.settings.allowCustomCommands ? " custom=allowed" : " custom=denied");
    }
    loadedSettings = loaded.settings;
    ww::resolveApps(&profile, loaded.settings, &fs, appletsFolder(), GetSystemMetrics(SM_CYSCREEN));
    for (const auto &warning : ww::lintProfile(profile))
        log(L"warning: %ls", widen(warning).c_str());
}

void loadProfileOrFallback(const std::wstring &path)
{
    ww::NativeFileSystem fs;
    ww::LoadedProfile loaded = ww::loadProfile(fs, narrow(path));
    profile = std::move(loaded.profile);
    profileSource = loaded.source;
    for (const auto &problem : loaded.problems)
        log(L"profile: %ls", widen(problem).c_str());
    if (loaded.needsAdmin()) {
        profileProblem = loaded.problems.empty() ? std::string() : loaded.problems.front();
        log(L"profile: using %hs profile; Admin View is needed", ww::sourceName(loaded.source));
    }
}

void writeStatus()
{
    if (statusPath.empty())
        return;
    // What it says, built first: the file is written only when that is new.
    std::string text = ww::statusHead(profileSource, profileProblem, settingsLine, stoyOn, stoyStyle, profile.layout);
    const auto number = [](long v) { return std::to_string(v); };
    text += std::string("admin ") + (admin.open ? "open" : "closed") + "\n";
    if (admin.open && admin.view) {
        // Admin View geometry in screen pixels, for automated tests and support.
        const auto rect = [&](const ww::Rect &r) {
            return number(r.x + admin.monitor.left) + " " + number(r.y + admin.monitor.top) + " " + number(r.width) + " " +
                   number(r.height);
        };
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
        text += "message " + ww::quoteFree(admin.view->message()) + "\n";
    }
    for (const auto &cell : cells) {
        char extra[64];
        std::snprintf(extra, sizeof extra, " pid=%lu window=%p", cell.pid,
                      static_cast<void *>(cell.tiled));
        text += supervisor->statusLine(cell.id, extra) + "\n";
    }
    for (const auto &cell : cells) {
        if (cell.ticker)
            text += ww::statusTicker(cell.id, *cell.ticker);
    }
    static std::string shown;
    if (text == shown && GetFileAttributesW(statusPath.c_str()) != INVALID_FILE_ATTRIBUTES)
        return;
    const std::wstring tmp = statusPath + L".tmp";
    FILE *file = nullptr;
    if (_wfopen_s(&file, tmp.c_str(), L"w") != 0 || !file)
        return;
    // Put in place only when written whole: a failed write (a full disk)
    // leaves the last status, and is tried again next time.
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (std::fclose(file) != 0 || !written ||
        !MoveFileExW(tmp.c_str(), statusPath.c_str(), MOVEFILE_REPLACE_EXISTING)) // atomic
        DeleteFileW(tmp.c_str());
    else
        shown = std::move(text);
}

// Commands from another Windows session (an SSH login cannot reach this
// desktop's windows): `wonderwall --profile P --send "stop 2"` appends lines
// to P.commands, and WonderWall runs and removes them here.
std::wstring inboxPath(const std::wstring &profile)
{
    return profile + L".commands";
}

bool handleCommand(const std::wstring &line);

void readInbox()
{
    const std::wstring inbox = inboxPath(profilePathForSave);
    const std::wstring taken = inbox + L".taken";
    if (!MoveFileExW(inbox.c_str(), taken.c_str(), MOVEFILE_REPLACE_EXISTING))
        return; // nothing queued
    ww::NativeFileSystem fs;
    std::string text, error;
    fs.read(narrow(taken), &text, &error);
    DeleteFileW(taken.c_str());
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        start = end + 1;
        if (line.empty())
            continue;
        log(L"control (from %ls): %hs", inbox.c_str(), line.c_str());
        if (!handleCommand(widen(line))) {
            PostQuitMessage(0);
            return;
        }
    }
}

// Notices `wonderwall config ...` (or an editor) changing the files.
ww::ChangeWatch fileWatch;
ww::ChangeWatch logoWatch; // a new logo.png is shown without restarting the apps
void reloadLogo();
int watchTicks = 0;

// Has one cell of the wall painted again.
void redrawCell(const ww::Rect &r)
{
    const RECT dirty{r.x, r.y, r.x + r.width, r.y + r.height};
    if (wall.window)
        InvalidateRect(wall.window, &dirty, FALSE);
}

// Cells that move (a ticker scrolls, tenths run): about 30 times a second
// only those cells of the wall are painted again.
void animateTickers()
{
    const auto rects = profile.layout.cellRects({0, 0, area.right - area.left, area.bottom - area.top}); // wall window coordinates
    const auto &layoutCells = profile.layout.cells();
    const double now = wallSeconds();
    bool any = false;
    for (std::size_t i = 0; i < layoutCells.size() && i < rects.size(); ++i) {
        Cell *cell = findCell(layoutCells[i].id);
        if (!cell)
            continue;
        if (ww::ui::nextFrame(cell, rects[i], now))
            redrawCell(rects[i]);
        any = any || ww::ui::mayMove(*cell);
    }
    if (!any)
        KillTimer(controlWindow, kTimerFrame);
}

void checkAppletFit(); // below: applets' size wishes and the note on the wall

void onTick()
{
    beat("timers");
    checkAppletFit();
    readInbox();
    keepWallInPlace(); // another window may have come between the cells and the wall
    startFetches();
    for (auto &cell : cells) {
        if (cell.builtinStopped) {
            cell.builtinStopped = false;
            log(L"cell %d: built-in app stopped", cell.id);
            supervisor->onExited(cell.id, ww::Clock::now());
        }
    }
    if (const std::time_t second = std::time(nullptr); second != wall.shown) { // the clocks show seconds
        wall.shown = second;
        for (const Cell &cell : cells)
            if (cell.ticksEachSecond())
                redrawCell(profile.layout.cellRect(cell.id, {0, 0, area.right - area.left, area.bottom - area.top}));
    }
    if (++watchTicks >= 4) { // once a second
        watchTicks = 0;
        ww::NativeFileSystem fs;
        for (auto &cell : cells) // globe cells: pins.json read again when it changed
            if (cell.globe)
                if (const std::string line = cell.globe->refresh(fs, wallSeconds()); !line.empty()) {
                    log(L"cell %d: %ls", cell.id, widen(line).c_str());
                    if (wall.window)
                        InvalidateRect(wall.window, nullptr, FALSE);
                }
        if (logoWatch.changed(fs))
            reloadLogo();
        if (fileWatch.changed(fs)) {
            const ww::LoadedProfile changed = ww::loadProfile(fs, narrow(profilePathForSave));
            if (changed.source != ww::ProfileSource::Profile) {
                log(L"%ls changed but cannot be used (%ls); keeping the current profile", profilePathForSave.c_str(),
                    widen(changed.problems.empty() ? std::string("?") : changed.problems.front()).c_str());
            } else {
                for (const auto &line : ww::describeProfileChanges(profile, changed.profile))
                    log(L"profile changed on disk: %ls", widen(line).c_str());
                const ww::LoadedSettings catalog = ww::loadSettings(fs, narrow(settingsPathInUse));
                if (!catalog.problem.empty())
                    log(L"%ls changed but is broken: %ls", settingsPathInUse.c_str(), widen(catalog.problem).c_str());
                for (const auto &line : ww::describeSettingsChanges(loadedSettings, catalog.settings))
                    log(L"catalog changed on disk: %ls", widen(line).c_str());
                // The same as after Save in Admin View: stop every cell and
                // start WonderWall again with the new files.
                log(L"profile or catalog changed on disk; restarting with it");
                restartAfterShutdown = true;
                PostQuitMessage(0);
            }
        }
    }
    supervisor->tick(ww::Clock::now());
    for (auto &cell : cells) {
        if (cell.tiled)
            placeTiled(cell); // safety net in case an event was missed
    }
    raiseStoy();
    writeStatus();
}

bool handleCommand(const std::wstring &line)
{
    const ww::Command command = ww::parseCommand(narrow(line));
    switch (command.kind) {
    case ww::Command::Kind::Invalid:
        log(L"control: %ls", widen(command.error).c_str());
        break;
    case ww::Command::Kind::Quit:
        return false;
    case ww::Command::Kind::Stoy:
        if (!command.style.empty())
            ww::image::parseStoyStyle(command.style, &stoyStyle);
        setStoy(command.toggle == ww::Command::Toggle::On ||
                (command.toggle == ww::Command::Toggle::Flip && !stoyOn));
        break;
    case ww::Command::Kind::Report:
        break;
    default: {
        std::string error;
        if (!supervisor->apply(command, ww::Clock::now(), &error))
            log(L"control: %ls", widen(error).c_str());
    }
    }
    writeStatus();
    return true;
}

void closeAdmin()
{
    admin.open = false;
    ShowWindow(admin.window, SW_HIDE);
    log(L"Admin View closed");
    if (stoyBeforeAdmin) { // back to the mode it was in
        stoyBeforeAdmin = false;
        setStoy(true);
    }
}

ww::NativeFileSystem pinFiles;
ww::AdminPin adminPin{pinFiles}; // the wait after wrong PINs lasts while WonderWall runs

void openAdmin(const wchar_t *why)
{
    if (admin.open)
        return;
    stoyBeforeAdmin = stoyOn;
    setStoy(false); // Admin View covers the screen; while scrambled it first only asks
    const HMONITOR monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof info;
    GetMonitorInfoW(monitor, &info);
    admin.monitor = info.rcMonitor;
    const RECT &m = admin.monitor;
    admin.view = std::make_unique<ww::AdminView>(
        profile, loadedSettings, ww::Rect{0, 0, m.right - m.left, m.bottom - m.top}, admin.metrics);
    {
        ww::NativeFileSystem fs;
        admin.view->setApplets(ww::findApplets(fs, appletsFolder()));
    }
    adminPin.useProfile(narrow(profilePathForSave));
    if (loadedSettings.adminPin)
        admin.view->requirePin(&adminPin, stoyBeforeAdmin);
    else if (stoyBeforeAdmin)
        admin.view->requireConfirmation("Admin View shows the layout and the apps. Open it? (Enter opens, Esc keeps it scrambled)");
    admin.open = true;
    SetWindowPos(admin.window, HWND_TOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top,
                 SWP_SHOWWINDOW);
    SetForegroundWindow(admin.window);
    SetFocus(admin.window);
    InvalidateRect(admin.window, nullptr, FALSE);
    log(L"Admin View opened (%ls)", why);
}

void applyAdminAction(const ww::AdminView::Action &action)
{
    using Kind = ww::AdminView::Action::Kind;
    switch (action.kind) {
    case Kind::Save: {
        ww::NativeFileSystem fs;
        std::string error;
        const bool ok = ww::saveProfile(fs, narrow(profilePathForSave), action.profile, &error);
        if (ok)
            for (const auto &line : ww::describeProfileChanges(profile, action.profile))
                log(L"saved in Admin View: %ls", widen(line).c_str());
        admin.view->onSaved(ok, error);
        if (ok) {
            // Apply the new layout: stop every cell, then start WonderWall again.
            log(L"profile saved; restarting with the new layout");
            restartAfterShutdown = true;
            PostQuitMessage(0);
        } else {
            log(L"profile save failed: %ls", widen(error).c_str());
        }
        break;
    }
    case Kind::SaveSettings: {
        ww::NativeFileSystem fs;
        std::string error;
        const bool ok = ww::saveSettings(fs, narrow(settingsPathInUse), action.settings, &error);
        if (ok) {
            for (const auto &line : ww::describeSettingsChanges(loadedSettings, action.settings))
                log(L"sources saved in Admin View: %ls", widen(line).c_str());
            loadedSettings = action.settings;
            // Not a change from outside: the running cells go on until Save.
            fileWatch.reset(fs);
        } else {
            log(L"saving sources failed: %ls", widen(error).c_str());
        }
        const ww::AdminView::Action next = admin.view->onSettingsSaved(ok, error); // a Save that starts the approved cells
        if (next.kind != Kind::Nothing)
            applyAdminAction(next);
        break;
    }
    case Kind::RestartCell: supervisor->restart(action.cell, ww::Clock::now()); break;
    case Kind::Quit:
        log(L"Quit in Admin View");
        PostQuitMessage(0);
        break;
    case Kind::Close: closeAdmin(); break;
    case Kind::Nothing: break;
    }
}

void sendToAdmin(const ww::ui::InputEvent &input)
{
    if (!admin.open || !admin.view)
        return;
    applyAdminAction(admin.view->handle(input));
    if (admin.open)
        InvalidateRect(admin.window, nullptr, FALSE);
    writeStatus();
}

// Bigger text (the news app): Consolas at about this pixel size, cached.
HFONT fontFor(int size)
{
    if (size <= 0)
        return admin.font;
    static std::map<int, HFONT> cache;
    HFONT &font = cache[size];
    if (!font)
        font = CreateFontW(-std::max(6, size * 8 / 10), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN,
                           L"Consolas");
    return font ? font : admin.font;
}

ww::ui::FontMetrics winMeasure(int size)
{
    if (size <= 0)
        return admin.metrics;
    static std::map<int, ww::ui::FontMetrics> cache;
    if (auto it = cache.find(size); it != cache.end())
        return it->second;
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, fontFor(size));
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SIZE m{};
    GetTextExtentPoint32W(dc, L"M", 1, &m);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    const ww::ui::FontMetrics metrics{static_cast<int>(m.cx), static_cast<int>(tm.tmHeight + tm.tmExternalLeading)};
    cache[size] = metrics;
    return metrics;
}

// Paints a core DisplayList with GDI.
void paintList(HDC dc, const ww::ui::DisplayList &list)
{
    for (const auto &cmd : list.commands()) {
        const COLORREF color = RGB(cmd.color.r, cmd.color.g, cmd.color.b);
        const RECT r{cmd.rect.x, cmd.rect.y, cmd.rect.x + cmd.rect.width, cmd.rect.y + cmd.rect.height};
        switch (cmd.kind) {
        case ww::ui::DrawCommand::Kind::Fill: {
            HBRUSH brush = CreateSolidBrush(color);
            FillRect(dc, &r, brush);
            DeleteObject(brush);
            break;
        }
        case ww::ui::DrawCommand::Kind::Frame: {
            HBRUSH brush = CreateSolidBrush(color);
            for (int i = 0; i < cmd.thickness; ++i) {
                const RECT inner{r.left + i, r.top + i, r.right - i, r.bottom - i};
                if (inner.right > inner.left && inner.bottom > inner.top)
                    FrameRect(dc, &inner, brush);
            }
            DeleteObject(brush);
            break;
        }
        case ww::ui::DrawCommand::Kind::Text: {
            const std::wstring text = widen(cmd.text);
            SetTextColor(dc, color);
            HGDIOBJ old = SelectObject(dc, fontFor(cmd.size));
            TextOutW(dc, cmd.rect.x, cmd.rect.y + 1, text.c_str(), static_cast<int>(text.size()));
            SelectObject(dc, old);
            break;
        }
        case ww::ui::DrawCommand::Kind::Clip:
            if (cmd.rect.width > 0 && cmd.rect.height > 0) {
                HRGN region = CreateRectRgn(r.left, r.top, r.right, r.bottom);
                SelectClipRgn(dc, region); // the DC keeps a copy
                DeleteObject(region);
            } else {
                SelectClipRgn(dc, nullptr);
            }
            break;
        case ww::ui::DrawCommand::Kind::Lines:
        case ww::ui::DrawCommand::Kind::Shape: {
            std::vector<POINT> points;
            points.reserve(cmd.points.size());
            for (const ww::ui::Point &p : cmd.points)
                points.push_back({p.x, p.y});
            if (cmd.kind == ww::ui::DrawCommand::Kind::Shape) {
                HBRUSH brush = CreateSolidBrush(color);
                HGDIOBJ oldBrush = SelectObject(dc, brush);
                HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
                Polygon(dc, points.data(), static_cast<int>(points.size()));
                SelectObject(dc, oldPen);
                SelectObject(dc, oldBrush);
                DeleteObject(brush);
            } else {
                LOGBRUSH lb{BS_SOLID, color, 0};
                HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                                        static_cast<DWORD>(std::max(1, cmd.thickness)), &lb, 0, nullptr);
                HGDIOBJ oldPen = SelectObject(dc, pen);
                Polyline(dc, points.data(), static_cast<int>(points.size()));
                SelectObject(dc, oldPen);
                DeleteObject(pen);
            }
            break;
        }
        case ww::ui::DrawCommand::Kind::Picture: { // a news feed's logo
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = cmd.rect.width;
            info.bmiHeader.biHeight = -cmd.rect.height; // top-down rows
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            SetDIBitsToDevice(dc, cmd.rect.x, cmd.rect.y, static_cast<DWORD>(cmd.rect.width),
                              static_cast<DWORD>(cmd.rect.height), 0, 0, 0, static_cast<UINT>(cmd.rect.height),
                              cmd.picture->data(), &info, DIB_RGB_COLORS);
            break;
        }
        }
    }
    SelectClipRgn(dc, nullptr);
}

// Applets' size wishes (app.json "size"), as the wall fits videos on macOS:
// the cells glide to where every wish fits as well as the grid allows, and
// a note says what happened and how to keep it.
ww::fitting::VideoFit shapeFit;
ULONGLONG appletFitDue = 0; // when to look at the wishes (a moment after the cells start)
ULONGLONG noteUntil = 0;
struct Glide
{
    bool on = false;
    ww::LayoutModel from, to;
    ULONGLONG start = 0;
} glide;
HWND noteWindow = nullptr;
ww::ui::DisplayList noteList;

LRESULT CALLBACK noteProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        HGDIOBJ oldFont = SelectObject(dc, admin.font);
        SetBkMode(dc, TRANSPARENT);
        paintList(dc, noteList);
        SelectObject(dc, oldFont);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCHITTEST)
        return HTTRANSPARENT; // clicks go to the cell under it
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void hideWallNote()
{
    if (noteWindow)
        ShowWindow(noteWindow, SW_HIDE);
    noteUntil = 0;
}

// A note at the bottom of the wall for a few seconds: what the wall did.
void showWallNote(const std::string &text)
{
    hideWallNote();
    if (text.empty() || stoyOn)
        return;
    if (!noteWindow) {
        WNDCLASSW noteClass{};
        noteClass.lpfnWndProc = noteProc;
        noteClass.hInstance = GetModuleHandleW(nullptr);
        noteClass.lpszClassName = kNoteClass;
        RegisterClassW(&noteClass);
        noteWindow = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kNoteClass, L"WonderWall note",
                                     WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    const int areaW = area.right - area.left, areaH = area.bottom - area.top;
    const int size = ww::ui::typographyFor(profile.textSize, areaH).small; // the wall's small text
    const ww::ui::FontMetrics m = winMeasure(size);
    const int pad = size / 2 + 6;
    const int w = std::min(areaW - 40, ww::ui::textLength(text) * m.charWidth + 2 * pad);
    const int h = m.lineHeight + 2 * pad;
    noteList = ww::ui::DisplayList();
    noteList.fill({0, 0, w, h}, ww::ui::colors::panel);
    noteList.frame({0, 0, w, h}, ww::ui::colors::running, 2);
    noteList.text(pad, pad, ww::ui::colors::text, text, size);
    SetWindowPos(noteWindow, HWND_TOPMOST, area.left + (areaW - w) / 2, area.top + areaH - h - 30, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(noteWindow, nullptr, TRUE);
    noteUntil = GetTickCount64() + 6000;
}

// Every applet's wish for its cell's shape, fitted together, and a word
// where a cell has fewer lines than its applet would like. Not while Admin
// View is open or the screen is scrambled.
void fitApplets()
{
    if (admin.open || stoyOn || glide.on) {
        appletFitDue = GetTickCount64() + 1000; // later
        return;
    }
    const ww::Rect wallArea{0, 0, area.right - area.left, area.bottom - area.top};
    const ww::ui::Typography type = ww::ui::typographyFor(profile.textSize, wallArea.height);
    ww::fitting::VideoFit::Change change;
    bool moved = false;
    for (const auto &app : profile.apps)
        if (app.aspectMax > 0 && app.problem.empty() &&
            shapeFit.appletWants(profile.layout, wallArea, app.cell, app.aspectMin, app.aspectMax, &change))
            moved = true; // each call counts every wish so far: the last change has them all
    const ww::LayoutModel after = moved ? change.layout : profile.layout;
    std::string note = moved ? change.message : std::string();
    for (const auto &app : profile.apps) {
        if (app.minLines <= 0 || !app.problem.empty())
            continue;
        const int lines = ww::fitting::linesThatFit(after.cellRect(app.cell, wallArea).height,
                                                    type.size(static_cast<ww::ui::TextLevel>(app.textLevel)));
        if (lines < app.minLines) {
            const std::string word = "Cell " + std::to_string(app.cell) + " has room for " + std::to_string(lines) +
                                     " lines; " + (app.name.empty() ? std::string("its applet") : "'" + app.name + "'") +
                                     " would like " + std::to_string(app.minLines) + ".";
            log(L"%ls", widen(word).c_str());
            note += (note.empty() ? "" : "  ") + word;
        }
    }
    if (moved) {
        log(L"applets' wishes fit the cells: %ls", widen(change.message).c_str());
        glide.on = true;
        glide.from = profile.layout;
        glide.to = change.layout;
        glide.start = GetTickCount64();
        SetTimer(controlWindow, kTimerGlide, 16, nullptr);
    }
    showWallNote(note);
}

void checkAppletFit()
{
    const ULONGLONG now = GetTickCount64();
    if (noteUntil && (now >= noteUntil || stoyOn))
        hideWallNote();
    if (appletFitDue && now >= appletFitDue) {
        appletFitDue = 0;
        fitApplets();
    }
}

// One step of a glide: the cells move, the apps' windows follow.
void stepGlide()
{
    const double t = glide.on ? std::min(1.0, static_cast<double>(GetTickCount64() - glide.start) / 800.0) : 1.0;
    const double eased = t * t * (3 - 2 * t);
    if (glide.on)
        profile.layout = t < 1 ? ww::fitting::blend(glide.from, glide.to, eased) : glide.to;
    for (auto &cell : cells)
        if (cell.tiled && IsWindow(cell.tiled))
            placeTiled(cell);
    InvalidateRect(wall.window, nullptr, FALSE);
    if (t >= 1) {
        glide.on = false;
        KillTimer(controlWindow, kTimerGlide);
        updateCellMasks();
    }
}

void paintAdmin(HDC target)
{
    const RECT &m = admin.monitor;
    const int w = m.right - m.left, h = m.bottom - m.top;
    // Double buffering: draw into a memory bitmap, then copy once.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, w, h);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    HGDIOBJ oldFont = SelectObject(dc, admin.font);
    SetBkMode(dc, TRANSPARENT);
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
    paintList(dc, list);
    BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

ww::ui::Key adminKey(WPARAM vk)
{
    switch (vk) {
    case VK_LEFT: return ww::ui::Key::Left;
    case VK_RIGHT: return ww::ui::Key::Right;
    case VK_UP: return ww::ui::Key::Up;
    case VK_DOWN: return ww::ui::Key::Down;
    case VK_RETURN: return ww::ui::Key::Enter;
    case VK_ESCAPE: return ww::ui::Key::Escape;
    case VK_F10: return ww::ui::Key::F10;
    case VK_TAB: return ww::ui::Key::Tab;
    case VK_BACK: return ww::ui::Key::Backspace;
    case VK_DELETE: return ww::ui::Key::Delete;
    case VK_HOME: return ww::ui::Key::Home;
    case VK_END: return ww::ui::Key::End;
    default: return ww::ui::Key::Unknown;
    }
}

void showAdminCursor(int x, int y)
{
    const auto cursor = admin.view->cursorAt(x, y);
    SetCursor(LoadCursorW(nullptr, cursor == ww::AdminView::Cursor::ResizeColumns ? IDC_SIZEWE
                                   : cursor == ww::AdminView::Cursor::ResizeRows   ? IDC_SIZENS
                                                                                    : IDC_ARROW));
}

LRESULT CALLBACK adminProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    ww::ui::InputEvent input;
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (admin.open && admin.view)
            paintAdmin(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETCURSOR: { // grid lines that can be dragged show a resize pointer
        if (LOWORD(lparam) != HTCLIENT || !admin.view)
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        POINT p{};
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        showAdminCursor(p.x, p.y);
        return TRUE;
    }
    case WM_ERASEBKGND:
        return 1; // painted completely in WM_PAINT
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE:
        if (msg == WM_MOUSEMOVE && !(wparam & MK_LBUTTON))
            return 0; // only drags matter
        if (msg == WM_MOUSEMOVE && admin.view) // while dragging there is no WM_SETCURSOR (capture)
            showAdminCursor(static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam)));
        input.kind = msg == WM_LBUTTONDOWN ? ww::ui::InputEvent::Kind::MouseDown
                     : msg == WM_LBUTTONUP ? ww::ui::InputEvent::Kind::MouseUp
                                           : ww::ui::InputEvent::Kind::MouseMove;
        input.x = static_cast<short>(LOWORD(lparam));
        input.y = static_cast<short>(HIWORD(lparam));
        input.shift = (wparam & MK_SHIFT) != 0; // a dragged line does not snap
        if (msg == WM_LBUTTONDOWN)
            SetCapture(hwnd);
        else if (msg == WM_LBUTTONUP)
            ReleaseCapture();
        sendToAdmin(input);
        return 0;
    case WM_MOUSEWHEEL: { // the wheel scrolls the app list, a row a notch (120)
        static int pending = 0;
        pending += GET_WHEEL_DELTA_WPARAM(wparam);
        const int rows = -pending / WHEEL_DELTA; // away from the user shows what is further up
        if (rows == 0)
            return 0; // a fine wheel: wait for a whole notch
        pending += rows * WHEEL_DELTA;
        POINT p{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))}; // screen coordinates
        ScreenToClient(hwnd, &p);
        input.kind = ww::ui::InputEvent::Kind::Scroll;
        input.x = p.x;
        input.y = p.y;
        input.rows = rows;
        sendToAdmin(input);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wparam == 'V' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) {
            // Ctrl+V (not AltGr): the clipboard's text, as if typed. WM_CHAR
            // then brings only a control character, which is not text.
            std::wstring clip;
            if (OpenClipboard(hwnd)) {
                if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
                    if (const auto *text = static_cast<const wchar_t *>(GlobalLock(data))) {
                        clip = text;
                        GlobalUnlock(data);
                    }
                }
                CloseClipboard();
            }
            input.kind = ww::ui::InputEvent::Kind::Text;
            input.text = ww::ui::pastedText(narrow(clip));
            if (!input.text.empty())
                sendToAdmin(input);
            return 0;
        }
        input.kind = ww::ui::InputEvent::Kind::KeyDown;
        input.key = adminKey(wparam);
        if (input.key != ww::ui::Key::Unknown && input.key != ww::ui::Key::F10)
            sendToAdmin(input); // F10 arrives through the global hotkey
        return 0;
    case WM_CHAR: {
        // Typed text (TranslateMessage applied the layout, Shift and AltGr).
        // UTF-16: a character outside the BMP comes as two messages.
        static wchar_t high = 0;
        const auto unit = static_cast<wchar_t>(wparam);
        std::uint32_t cp = 0;
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            high = unit;
            return 0;
        }
        if (unit >= 0xDC00 && unit <= 0xDFFF) {
            if (high)
                cp = 0x10000 + ((static_cast<std::uint32_t>(high) - 0xD800) << 10) + (unit - 0xDC00);
        } else {
            cp = unit;
        }
        high = 0;
        input.kind = ww::ui::InputEvent::Kind::Text;
        input.text = ww::ui::utf8(cp); // empty for control characters (Tab, Enter, Backspace, Ctrl+...)
        if (!input.text.empty())
            sendToAdmin(input);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

void initAdmin(HINSTANCE instance)
{
    WNDCLASSW adminClass{};
    adminClass.lpfnWndProc = adminProc;
    adminClass.hInstance = instance;
    adminClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    adminClass.lpszClassName = kAdminClass;
    RegisterClassW(&adminClass);
    admin.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kAdminClass,
                                   L"WonderWall Admin View", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                   instance, nullptr);
    // Consolas ships with Windows: a fixed-width font, no font files needed.
    admin.font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    HDC dc = GetDC(admin.window);
    HGDIOBJ old = SelectObject(dc, admin.font);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(admin.window, dc);
    admin.metrics.charWidth = std::max<int>(1, tm.tmAveCharWidth);
    admin.metrics.lineHeight = std::max<int>(1, tm.tmHeight) + 2;
}

LRESULT CALLBACK controlProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_COPYDATA: {
        const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(lparam);
        if (data->dwData != kCopyDataCommand || data->cbData > 1024 || data->cbData % 2)
            return FALSE;
        std::wstring line(static_cast<const wchar_t *>(data->lpData), data->cbData / 2);
        if (!handleCommand(line))
            PostQuitMessage(0);
        return TRUE;
    }
    case WM_HOTKEY:
        if (wparam == kHotkeyF10) {
            // Recovery path, always reachable: opens Admin View, or acts as
            // Close inside it.
            if (admin.open) {
                ww::ui::InputEvent input;
                input.kind = ww::ui::InputEvent::Kind::KeyDown;
                input.key = ww::ui::Key::F10;
                sendToAdmin(input);
            } else {
                openAdmin(L"F10");
            }
        } else if (wparam == kHotkeyF9) {
            setStoy(!stoyOn); // the whole screen, whatever the cells are set to
        }
        return 0;
    case WM_TIMER:
        if (wparam == kTimerStoy) {
            // The crawl moves every tick (25 a second), static on 3 of 5 (15 a second).
            static unsigned tick = 0;
            const bool staticFrame = ++tick % 5 < 3;
            const auto step = [&](Mask &m) {
                if (m.look == ww::image::StoyStyle::Crawl) {
                    crawlFrameFor(m);
                    InvalidateRect(m.window, nullptr, FALSE);
                } else if (m.look == ww::image::StoyStyle::Static && staticFrame) {
                    InvalidateRect(m.window, nullptr, FALSE);
                }
            };
            for (Mask &m : cellMasks)
                step(m);
            if (stoyOn)
                step(screenMask);
        } else if (wparam == kTimerFrame) {
            animateTickers();
        } else if (wparam == kTimerGlide) {
            stepGlide();
        } else {
            onTick();
        }
        return 0;
    case kMsgLook:
        if (stoyOn && wparam <= static_cast<WPARAM>(ww::image::kMaxStoyLook)) {
            stoyStyle = static_cast<ww::image::StoyStyle>(wparam);
            setStoy(true);
        }
        return 0;
    case kMsgJob:
        onJobMessage(static_cast<DWORD>(wparam), static_cast<ULONG_PTR>(lparam));
        return 0;
    case kMsgFeed:
        deliverFeed(reinterpret_cast<FeedResult *>(lparam));
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

// A top-down 32-bit DIB description for B,G,R,X pixels.
BITMAPINFO dibInfo(int w, int h)
{
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h; // negative: rows top to bottom
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    return info;
}

std::wstring logoPathFor(const std::wstring &profilePath);

// v4: the text is painted once into a column (Consolas, with GDI), then every
// frame of every crawl is made from it.
ww::image::Gray crawlText;
ULONGLONG crawlStart = 0;

void loadCrawlText()
{
    const std::wstring logo = logoPathFor(profilePathForSave);
    const std::wstring file = logo.substr(0, logo.size() - 8) + widen(ww::image::stoyFileName(ww::image::StoyStyle::Crawl));
    std::string text, error;
    ww::NativeFileSystem fs;
    if (!fs.read(narrow(file), &text, &error))
        log(L"scramble v4: cannot read %ls (%ls), showing the built-in text", file.c_str(), widen(error).c_str());
    int w = 0, h = 0;
    const ww::ui::DisplayList list = ww::image::crawlColumn(ww::image::crawlLines(text), 48, winMeasure, &w, &h);
    const BITMAPINFO info = dibInfo(w, h);
    void *bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    crawlText = {};
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
        paintList(dc, list);
        GdiFlush();
        crawlText = ww::image::grayFromBgra(static_cast<const std::uint8_t *>(bits), w, h, w * 4);
        SelectObject(dc, old);
    }
    if (bitmap)
        DeleteObject(bitmap);
    DeleteDC(dc);
    crawlStart = GetTickCount64();
}

// Once no mask runs the crawl, its text goes back to the system too.
void releaseStoyMemory()
{
    const auto crawls = [](const Mask &m) { return m.look == ww::image::StoyStyle::Crawl; };
    if (!(stoyOn && crawls(screenMask)) && std::none_of(cellMasks.begin(), cellMasks.end(), crawls))
        crawlText = {};
}

void crawlFrameFor(Mask &m)
{
    ww::image::crawlFrame(crawlText, m.w, m.h, static_cast<double>(GetTickCount64() - crawlStart) / 1000.0, &m.picture);
}

void planMask(Mask &m)
{
    std::vector<std::uint8_t>().swap(m.picture);
    if (m.look == ww::image::StoyStyle::Static)
        return;
    if (m.look == ww::image::StoyStyle::Crawl) {
        loadCrawlText(); // read now, so a replaced scramble-v4.txt shows
        crawlFrameFor(m);
        return;
    }
    const std::wstring logo = logoPathFor(profilePathForSave);
    const std::wstring file = logo.substr(0, logo.size() - 8) + widen(ww::image::stoyFileName(m.look)); // 8: "logo.png"
    std::string png, error;
    ww::NativeFileSystem fs;
    if (!fs.read(narrow(file), &png, &error))
        log(L"scramble %ls: cannot read %ls (%ls), showing a built-in broken screen",
            widen(ww::image::stoyStyleName(m.look)).c_str(), file.c_str(), widen(error).c_str());
    m.picture = ww::image::stoyPicture(m.look, m.w, m.h, static_cast<std::uint32_t>(GetTickCount64()), png);
}

const Mask *maskOf(HWND hwnd)
{
    if (hwnd == stoyWindow)
        return &screenMask;
    for (const Mask &m : cellMasks)
        if (m.window == hwnd)
            return &m;
    return nullptr;
}

// Paints a mask: its picture or crawl frame, or static.
void paintMask(HDC target, const Mask *m, int w, int h)
{
    if (m && !m->picture.empty() && m->picture.size() == static_cast<std::size_t>(m->w) * static_cast<std::size_t>(m->h) * 4) {
        const BITMAPINFO info = dibInfo(m->w, m->h);
        SetDIBitsToDevice(target, 0, 0, static_cast<DWORD>(m->w), static_cast<DWORD>(m->h), 0, 0, 0, static_cast<UINT>(m->h),
                          m->picture.data(), &info, DIB_RGB_COLORS);
        return;
    }
    if (stoyTiles.empty())
        return;
    const auto &tile = stoyTiles[stoyFrame++ % stoyTiles.size()];
    const BITMAPINFO info = dibInfo(256, 256);
    const int dx = -static_cast<int>(GetTickCount64() * 7919 % 256), dy = -static_cast<int>(GetTickCount64() * 104729 % 256);
    for (int y = dy; y < h; y += 256)
        for (int x = dx; x < w; x += 256)
            SetDIBitsToDevice(target, x, y, 256, 256, 0, 0, 0, 256, tile.data(), &info, DIB_RGB_COLORS);
}

LRESULT CALLBACK stoyProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1; // the static covers everything
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r{};
        GetClientRect(hwnd, &r);
        paintMask(dc, maskOf(hwnd), r.right, r.bottom);
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

std::wstring logoPathFor(const std::wstring &profilePath)
{
    return (std::filesystem::path(profilePath).parent_path() / L"logo.png").wstring();
}

void loadLogo(const std::wstring &path);

void reloadLogo()
{
    wall.scaled.clear();
    wall.logo = {};
    loadLogo(logoPathFor(profilePathForSave));
    log(L"logo %ls", wall.logo.width > 0 ? L"changed" : L"removed");
    if (wall.window)
        InvalidateRect(wall.window, nullptr, FALSE);
}

void loadLogo(const std::wstring &path)
{
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in)
        return; // no logo: empty cells stay plain
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    if (!ww::image::decodePng(data, &wall.logo, &error)) {
        log(L"logo %ls: %ls", path.c_str(), widen(error).c_str());
        wall.logo = {};
        return;
    }
    log(L"logo %ls: %dx%d", path.c_str(), wall.logo.width, wall.logo.height);
}

// The buffer the wall is painted in, `w` x `h`: made once and kept, not for
// every frame. False when Windows has no room for it.
bool wallBuffer(HDC target, int w, int h)
{
    if (wall.bitmap && wall.bufferSize.cx == w && wall.bufferSize.cy == h)
        return true;
    if (!wall.buffer)
        wall.buffer = CreateCompatibleDC(target);
    if (!wall.buffer)
        return false;
    if (wall.bitmap) {
        SelectObject(wall.buffer, wall.firstBitmap);
        DeleteObject(wall.bitmap);
    }
    wall.bitmap = CreateCompatibleBitmap(target, w, h);
    if (!wall.bitmap)
        return false;
    wall.firstBitmap = SelectObject(wall.buffer, wall.bitmap);
    wall.bufferSize = {w, h};
    SetBkMode(wall.buffer, TRANSPARENT);
    return true;
}

// Paints what Windows asks for (`dirty` is the box around it) and leaves the
// other cells alone. `target` is clipped to exactly what is asked for, so
// RectVisible also skips a cell between two that move.
void paintWall(HDC target, const RECT &dirty)
{
    beat("drawing the wall (clock, news, logo)");
    const int w = area.right - area.left, h = area.bottom - area.top;
    if (w <= 0 || h <= 0 || !wallBuffer(target, w, h))
        return;
    const HDC dc = wall.buffer;
    HGDIOBJ oldFont = SelectObject(dc, admin.font);
    const ww::Rect screen{0, 0, w, h}; // window coordinates: the wall covers the work area
    const ww::Rect asked{dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top};
    ww::ui::DisplayList list;
    list.fill(asked, profile.layout.borders() ? ww::ui::colors::divider : ww::ui::colors::background);
    const auto rects = profile.layout.cellRects(screen);
    const auto &layoutCells = profile.layout.cells();
    std::vector<ww::Rect> logoCells;
    for (size_t i = 0; i < layoutCells.size() && i < rects.size(); ++i) {
        const ww::Rect &r = rects[i];
        const RECT box{r.x, r.y, r.x + r.width, r.y + r.height};
        if (!RectVisible(target, &box))
            continue;
        if (profile.layout.borders()) // the gaps between the cells are the borders
            list.fill(r, ww::ui::colors::background);
        const Cell *cell = findCell(layoutCells[i].id);
        if (cell && cell->showsBuiltin())
            ww::ui::renderBuiltin(&list, r, *cell, wallSeconds(), admin.metrics, winMeasure);
        else if (!profile.appForCell(layoutCells[i].id))
            logoCells.push_back(r);
    }
    paintList(dc, list);
    if (wall.logo.width > 0) {
        for (const ww::Rect &r : logoCells) {
            const auto key = std::make_pair(r.width, r.height);
            auto it = wall.scaled.find(key);
            if (it == wall.scaled.end()) {
                ww::image::Rgba small = ww::image::scaleToFit(wall.logo, r.width * 6 / 10, r.height * 6 / 10);
                small.pixels = ww::image::toBgra(small, ww::ui::colors::background);
                it = wall.scaled.emplace(key, std::move(small)).first;
            }
            const ww::image::Rgba &img = it->second;
            if (img.width <= 0)
                continue;
            const BITMAPINFO info = dibInfo(img.width, img.height);
            SetDIBitsToDevice(dc, r.x + (r.width - img.width) / 2, r.y + (r.height - img.height) / 2,
                              static_cast<DWORD>(img.width), static_cast<DWORD>(img.height), 0, 0, 0,
                              static_cast<UINT>(img.height), img.pixels.data(), &info, DIB_RGB_COLORS);
        }
    }
    BitBlt(target, asked.x, asked.y, asked.width, asked.height, dc, asked.x, asked.y, SRCCOPY);
    SelectObject(dc, oldFont);
}

// The wall (clock, news, logo, empty cells) lies directly under the cell
// windows, so no other window can come between: not the desktop icons
// (Windows 11 keeps them in a full-screen WorkerW), not a File Explorer or
// console window left open on a development machine. As the shell there is
// nothing else anyway. With no cell window yet, the wall goes to the top of
// the ordinary (not topmost) windows.
BOOL CALLBACK findLowestCellWindow(HWND hwnd, LPARAM lparam)
{
    if (IsWindowVisible(hwnd) &&
        std::any_of(cells.begin(), cells.end(), [hwnd](const Cell &c) { return c.tiled == hwnd; }))
        *reinterpret_cast<HWND *>(lparam) = hwnd; // top to bottom: the last one found is the lowest
    return TRUE;
}

HWND wallInsertAfter()
{
    HWND lowest = nullptr;
    EnumWindows(findLowestCellWindow, reinterpret_cast<LPARAM>(&lowest));
    return lowest ? lowest : HWND_TOP;
}

// True when nothing but cell windows (and topmost windows) lie above the wall.
bool wallInPlace()
{
    const HWND after = wallInsertAfter();
    if (after != HWND_TOP)
        return GetWindow(after, GW_HWNDNEXT) == wall.window;
    const HWND above = GetWindow(wall.window, GW_HWNDPREV);
    return !above || (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST);
}

void keepWallInPlace()
{
    if (embedMode)
        return; // an ordinary window: the user decides what is in front
    if (wall.window && !wallInPlace())
        SetWindowPos(wall.window, wallInsertAfter(), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// A click on the wall (it never takes the focus itself) brings WonderWall
// forward: the click is input to this process, so it may hand the
// foreground to the front cell window; the foreground hook then raises the
// other cells and the wall. With no cell window, the wall comes forward.
BOOL CALLBACK findFrontCellWindow(HWND hwnd, LPARAM lparam)
{
    if (IsWindowVisible(hwnd) &&
        std::any_of(cells.begin(), cells.end(), [hwnd](const Cell &c) { return c.tiled == hwnd; })) {
        *reinterpret_cast<HWND *>(lparam) = hwnd; // top to bottom: the first one is the front
        return FALSE;
    }
    return TRUE;
}

void bringWallForward()
{
    HWND front = nullptr;
    EnumWindows(findFrontCellWindow, reinterpret_cast<LPARAM>(&front));
    if (front) {
        SetForegroundWindow(front);
        raiseCells(front);
    } else {
        SetWindowPos(wall.window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    raiseStoy();
}

LRESULT CALLBACK wallProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (embedMode && msg == WM_SETFOCUS) { // activated again: the keyboard goes back to the app
        if (focusedApp && IsWindow(focusedApp))
            SetFocus(focusedApp);
        return 0;
    }
    if (embedMode && (msg == WM_MOUSEACTIVATE || msg == WM_WINDOWPOSCHANGING || msg == WM_LBUTTONDOWN ||
                      msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN))
        return DefWindowProcW(hwnd, msg, wparam, lparam); // an ordinary window: activates and moves freely
    switch (msg) {
    case WM_MOUSEACTIVATE: // a click on the clock, news or an empty cell brings the wall forward
        bringWallForward();
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        bringWallForward();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_WINDOWPOSCHANGING: { // always directly under the cell windows
        auto *pos = reinterpret_cast<WINDOWPOS *>(lparam);
        if (!(pos->flags & SWP_NOZORDER)) {
            pos->hwndInsertAfter = wallInsertAfter();
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paintWall(dc, ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

int sendCommand(const wchar_t *command, const wchar_t *profile)
{
    HWND target = FindWindowW(kControlClass, nullptr);
    if (!target && profile) {
        // Not on this desktop (e.g. an SSH session): leave it in the inbox.
        const std::wstring inbox = inboxPath(profile);
        HANDLE file = CreateFileW(inbox.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            std::fwprintf(stderr, L"cannot write %ls (%lu)\n", inbox.c_str(), GetLastError());
            return 1;
        }
        const std::string line = narrow(command) + "\r\n";
        DWORD written = 0;
        const BOOL ok = WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        CloseHandle(file);
        if (!ok)
            return 1;
        std::fwprintf(stdout, L"queued in %ls; a running WonderWall picks it up within a second\n", inbox.c_str());
        return 0;
    }
    if (!target) {
        std::fwprintf(stderr, L"no running WonderWall found\n");
        return 1;
    }
    COPYDATASTRUCT data{};
    data.dwData = kCopyDataCommand;
    data.cbData = static_cast<DWORD>(std::wcslen(command) * sizeof(wchar_t));
    data.lpData = const_cast<wchar_t *>(command);
    DWORD_PTR result = 0;
    SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
                        SMTO_ABORTIFHUNG, 5000, &result);
    return result ? 0 : 1;
}

std::string helpText()
{
    return ww::cli::programHelp(
        "  --embed                the app windows become part of the WonderWall window: no\n"
        "                         frames, fullscreen video stays in its cell (recommended)\n"
        "  --log FILE             write the log to FILE (start.cmd: wonderwall.log)\n"
        "  --status FILE          write the state of every cell to FILE, all the time\n");
}

void usage()
{
    std::fputs(helpText().c_str(), stderr);
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *profilePath = nullptr;
    const wchar_t *logPath = nullptr;
    std::wstring settingsPath;
    bool configCommand = false;
    std::vector<std::string> configArgs;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--help" || arg == L"-h" || arg == L"/?" || (arg == L"help" && i == 1)) {
            SetConsoleOutputCP(CP_UTF8);
            std::fputs(helpText().c_str(), stdout);
            return 0;
        }
        if (arg == L"--version") {
            std::printf("WonderWall %s\n", ww::version().c_str());
            return 0;
        }
        if (arg == L"--send" && i + 1 < argc) {
            const wchar_t *profile = nullptr;
            for (int j = 1; j + 1 < argc; ++j) {
                if (std::wstring(argv[j]) == L"--profile")
                    profile = argv[j + 1];
            }
            return sendCommand(argv[i + 1], profile);
        }
        if (arg == L"config") { // the rest are config words: no windows at all (works over SSH)
            configCommand = true;
            for (int j = i + 1; j < argc; ++j)
                configArgs.push_back(narrow(argv[j]));
            break;
        }
        if (arg == L"--profile" && i + 1 < argc) {
            profilePath = argv[++i];
        } else if (arg == L"--settings" && i + 1 < argc) {
            settingsPath = argv[++i];
        } else if (arg == L"--status" && i + 1 < argc) {
            statusPath = argv[++i];
        } else if (arg == L"--scrambled" && i + 1 < argc) {
            startScrambled = true;
            const int look = _wtoi(argv[++i]);
            if (look >= 0 && look <= ww::image::kMaxStoyLook)
                stoyStyle = static_cast<ww::image::StoyStyle>(look);
        } else if (arg == L"--embed") {
            embedMode = true;
        } else if (arg == L"--log" && i + 1 < argc) {
            logPath = argv[++i]; // opened once this is known to be the only WonderWall
        } else {
            usage();
            return 2;
        }
    }
    if (configCommand) {
        SetConsoleOutputCP(CP_UTF8); // app names may have æøå
        if (!profilePath) {
            const bool help = !configArgs.empty() && configArgs[0] == "help";
            std::fputs(ww::cli::usage().c_str(), help ? stdout : stderr);
            return help ? 0 : 2;
        }
        ww::NativeFileSystem fs;
        const ww::cli::Result result =
            ww::cli::config(configArgs, fs, narrow(profilePath),
                            narrow(settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath));
        std::fputs(result.out.c_str(), stdout);
        std::fputs(result.err.c_str(), stderr);
        return result.exitCode;
    }
    if (!profilePath) {
        usage();
        return 2;
    }
    // One WonderWall per Windows session: a second start (from a cell's own
    // command line, a double click) would fight the first over the same
    // windows. It brings the running one forward and leaves. Released by
    // Windows when the process ends, also after a crash.
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\WonderWall.Running");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        std::fprintf(stderr, "[wonderwall] WonderWall is already running; F10 opens its Admin View, "
                             "--send and config control it\n");
        if (const HWND running = FindWindowW(kWallClass, nullptr);
            running && !(GetWindowLongPtrW(running, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) {
            ShowWindow(running, SW_RESTORE);
            SetForegroundWindow(running);
        }
        return 3;
    }
    if (logPath) {
        std::string error;
        if (!logFile.open(std::filesystem::path(logPath), 1u << 20, &error))
            std::fprintf(stderr, "[wonderwall] %s\n", error.c_str());
    }
    // Never a black screen: a broken profile falls back to the last good one,
    // or to a safe default, and the status says so.
    profilePathForSave = profilePath;
    loadProfileOrFallback(profilePath);
    applySettings(settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath);
    {
        ww::NativeFileSystem fs;
        fileWatch.setPaths({narrow(profilePath),
                            narrow(settingsPath.empty() ? defaultSettingsPath(profilePath) : settingsPath)});
        logoWatch.setPaths({narrow(logoPathFor(profilePath))});
        fileWatch.reset(fs);
        logoWatch.reset(fs);
        DeleteFileW(inboxPath(profilePath).c_str()); // stale commands from before this start
    }

    // Physical pixels everywhere, so cell rectangles are exact on any DPI.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW controlClass{};
    controlClass.lpfnWndProc = controlProc;
    controlClass.hInstance = instance;
    controlClass.lpszClassName = kControlClass;
    RegisterClassW(&controlClass);
    // A hidden top-level window (not message-only) so FindWindow and
    // WM_COPYDATA from the --send client can reach it.
    controlWindow = CreateWindowExW(WS_EX_TOOLWINDOW, kControlClass, L"WonderWall control",
                                    WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);

    WNDCLASSW stoyClass{};
    stoyClass.lpfnWndProc = stoyProc;
    stoyClass.hInstance = instance;
    stoyClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH));
    stoyClass.lpszClassName = kStoyClass;
    RegisterClassW(&stoyClass);
    stoyWindow = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kStoyClass,
                                 L"WonderWall scramble", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                 instance, nullptr);

    for (std::uint32_t seed = 1; seed <= 6; ++seed)
        stoyTiles.push_back(ww::image::noiseTile(256, seed * 2654435761u, 2));

    initAdmin(instance);

    WNDCLASSW wallClass{};
    wallClass.lpfnWndProc = wallProc;
    wallClass.hInstance = instance;
    wallClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wallClass.lpszClassName = kWallClass;
    RegisterClassW(&wallClass);
    loadLogo(logoPathFor(profilePath));
    {
        wchar_t env[8] = {};
        if (GetEnvironmentVariableW(L"WONDERWALL_EMBED", env, 8) && env[0] == L'1')
            embedMode = true;
    }
    if (embedMode) {
        WNDCLASSW hostClass{};
        hostClass.lpfnWndProc = hostProc;
        hostClass.hInstance = instance;
        hostClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        hostClass.lpszClassName = kHostClass;
        RegisterClassW(&hostClass);
        log(L"embed mode: app windows become part of the wall (experiment)");
    }
    wall.window = CreateWindowExW(embedMode ? WS_EX_APPWINDOW : (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE), kWallClass,
                                  embedMode ? L"WonderWall" : L"WonderWall wall",
                                  embedMode ? (WS_POPUP | WS_CLIPCHILDREN) : WS_POPUP,
                                  area.left, area.top, area.right - area.left, area.bottom - area.top, nullptr,
                                  nullptr, instance, nullptr);
    SetWindowPos(wall.window, wallInsertAfter(), area.left, area.top, area.right - area.left, area.bottom - area.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);

    if (!RegisterHotKey(controlWindow, kHotkeyF10, MOD_NOREPEAT, VK_F10))
        log(L"warning: F10 hotkey is already taken (%lu)", GetLastError());
    RegisterHotKey(controlWindow, kHotkeyF9, MOD_NOREPEAT, VK_F9);

    completionPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    HANDLE thread = CreateThread(nullptr, 0, jobThread, nullptr, 0, nullptr);

    const HWINEVENTHOOK hooks[] = {
        SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, onWinEvent, 0, 0,
                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
        SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY, nullptr, onWinEvent, 0, 0,
                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
        SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                        onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, onWinEvent, 0, 0,
                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
        SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, nullptr, onWinEvent, 0, 0,
                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
        SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, onWinEvent,
                        0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
    };

    for (const auto &layoutCell : profile.layout.cells()) {
        Cell cell;
        cell.id = layoutCell.id;
        cells.push_back(cell);
    }
    supervisor = std::make_unique<ww::Supervisor>(profile, backend);
    ww::ui::setWallTypography(ww::ui::typographyFor(profile.textSize, area.bottom - area.top), winMeasure); // built-in tools
    supervisor->startAll(ww::Clock::now());
    appletFitDue = GetTickCount64() + 1500; // once the cells are up: the applets' wishes
    updateCellMasks(); // cells scrambled in the profile are covered from the start
    log(L"WonderWall %ls", widen(ww::version()).c_str());
    log(L"running, work area %ldx%ld at %ld,%ld", area.right - area.left, area.bottom - area.top,
        area.left, area.top);
    if (startScrambled)
        setStoy(true); // restarted after Save while scrambled: still scrambled

    if (profileSource != ww::ProfileSource::Profile)
        openAdmin(L"the profile could not be used");
    SetTimer(controlWindow, kTimerTick, 250, nullptr);
    writeStatus();
    watchdog = std::make_unique<ww::Watchdog>([](const std::string &message) { log(L"%ls", widen(message).c_str()); });
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        beat("handling a window message");
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        beat("waiting for messages");
    }

    watchdog.reset(); // shutting down may take its time on purpose
    log(L"shutting down");
    supervisor->stopAll(ww::Clock::now());
    const ULONGLONG deadline = GetTickCount64() + 4000;
    while (!supervisor->allDown() && GetTickCount64() < deadline) {
        // Keep pumping: job notifications arrive as window messages.
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        supervisor->tick(ww::Clock::now()); // forced termination after the stop timeout
    }
    for (auto hook : hooks)
        UnhookWinEvent(hook);
    if (embedMode)
        releaseEmbedded();
    for (auto &cell : cells) {
        if (cell.job) {
            TerminateJobObject(cell.job, 0);
            CloseHandle(cell.job);
        }
    }
    PostQueuedCompletionStatus(completionPort, 0, static_cast<ULONG_PTR>(-1), nullptr);
    WaitForSingleObject(thread, 2000);
    writeStatus();
    if (restartAfterShutdown) {
        // Start a fresh WonderWall with the same command line; scrambled
        // again if it was. Only one WonderWall may run: this one lets go
        // first, or the new one would see it and leave.
        std::wstring commandLine = GetCommandLineW();
        if (const auto at = commandLine.find(L" --scrambled "); at != std::wstring::npos)
            commandLine.resize(at); // added by an earlier restart: always last
        if (stoyOn || stoyBeforeAdmin)
            commandLine += L" --scrambled " + std::to_wstring(static_cast<int>(stoyStyle));
        if (single)
            CloseHandle(single);
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION info{};
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (CreateProcessW(exe, commandLine.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                           &startup, &info)) {
            CloseHandle(info.hThread);
            CloseHandle(info.hProcess);
        } else {
            log(L"restart failed (%lu)", GetLastError());
            return 1;
        }
    }
    return 0;
}
