// WonderWall Windows shell spike.
//
// Question this spike answers: can WonderWall place real, interactive
// application windows in grid cells on Windows, and start, stop and restart
// those applications reliably, using only Win32 (no Qt, no extra libraries)?
//
// Approach: no cross-process SetParent. Each application stays a top-level
// window; WonderWall removes its frame, positions it in the cell and keeps it
// there by watching window events. Each cell runs in its own Job Object, so
// the whole process tree belongs to the cell and stop kills all of it.
//
// Scope: layout and apps from a WonderWall profile (JSON), STOY privacy mask,
// F10 recovery hotkey (F9 toggles STOY in the spike), owned windows (dialogs)
// centered in their cell, and a WM_COPYDATA control channel used by tests and
// a future Admin View (`wonderwall-win32-spike --send "stop 2"`).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/process/command_line.h"
#include "core/profile/profile.h"

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kControlClass[] = L"WonderWallSpikeControl";
constexpr wchar_t kStoyClass[] = L"WonderWallSpikeStoy";
constexpr ULONG_PTR kCopyDataCommand = 0x5757; // "WW"
constexpr UINT kMsgJob = WM_APP + 1;           // wParam = message, lParam = cell index
constexpr UINT_PTR kTimerTick = 1;
constexpr int kHotkeyF10 = 1;
constexpr int kHotkeyF9 = 2;

enum class CellState { Stopped, Running, Exited };

struct Cell {
    int id = 0;                // layout cell id from the profile
    std::wstring command;      // empty: the cell has no application
    HANDLE job = nullptr;
    HANDLE process = nullptr;  // leader, kept only for diagnostics
    DWORD pid = 0;
    CellState state = CellState::Stopped;
    bool userStopped = false;
    ULONGLONG killAt = 0;      // GetTickCount64 deadline for TerminateJobObject
    ULONGLONG restartAt = 0;
    int restarts = 0;
    HWND tiled = nullptr;
};

ww::Profile profile;
std::vector<Cell> cells;
HWND controlWindow = nullptr;
HWND stoyWindow = nullptr;
bool stoyOn = false;
bool restartPolicy = false;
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

bool loadProfile(const wchar_t *path)
{
    FILE *file = nullptr;
    if (_wfopen_s(&file, path, L"rb") != 0 || !file) {
        log(L"cannot read profile %ls", path);
        return false;
    }
    std::string text;
    char buffer[4096];
    size_t n;
    while ((n = std::fread(buffer, 1, sizeof buffer, file)) > 0 && text.size() < 2 * 1024 * 1024)
        text.append(buffer, n);
    std::fclose(file);
    std::string error;
    if (!ww::Profile::fromJson(text, &profile, &error)) {
        log(L"invalid profile %ls: %ls", path, widen(error).c_str());
        return false;
    }
    return true;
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

void stripFrame(HWND hwnd)
{
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU;
    if (style & frame)
        SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~frame);
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR exFrame = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE |
                             WS_EX_WINDOWEDGE | WS_EX_TOPMOST;
    if (ex & exFrame)
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~exFrame);
}

void placeTiled(Cell &cell)
{
    HWND hwnd = cell.tiled;
    if (!IsWindow(hwnd))
        return;
    if (IsZoomed(hwnd) || IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE); // the cell is the only allowed size
    stripFrame(hwnd);
    const RECT r = cellRect(cell);
    RECT now{};
    GetWindowRect(hwnd, &now);
    if (!EqualRect(&now, &r) || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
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

void raiseStoy()
{
    if (stoyOn)
        SetWindowPos(stoyWindow, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void setStoy(bool on)
{
    stoyOn = on;
    if (on) {
        const HMONITOR monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        GetMonitorInfoW(monitor, &info);
        const RECT m = info.rcMonitor;
        SetWindowPos(stoyWindow, HWND_TOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        ShowWindow(stoyWindow, SW_HIDE);
    }
    log(L"STOY %ls", on ? L"on" : L"off");
}

// Decide what a newly shown or moved top-level window is.
void handleWindow(HWND hwnd)
{
    if (hwnd == stoyWindow || hwnd == controlWindow || !isCandidateTopLevel(hwnd))
        return;
    const int index = cellOfWindow(hwnd);
    if (index < 0)
        return; // not ours: the spike leaves foreign windows alone
    Cell &cell = cells[index];
    if (cell.tiled && !IsWindow(cell.tiled))
        cell.tiled = nullptr;

    const HWND owner = GetWindow(hwnd, GW_OWNER);
    if (hwnd == cell.tiled) {
        placeTiled(cell);
    } else if (!cell.tiled && !owner) {
        cell.tiled = hwnd;
        log(L"cell %d: tiled window %p", cell.id, static_cast<void *>(hwnd));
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
    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
        for (auto &cell : cells) {
            if (cell.tiled == hwnd && (event == EVENT_OBJECT_DESTROY || !IsWindowVisible(hwnd)))
                cell.tiled = nullptr;
        }
        return;
    }
    if (event == EVENT_SYSTEM_FOREGROUND) {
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

void startCell(Cell &cell, int index)
{
    if (cell.state == CellState::Running || cell.command.empty())
        return;
    if (cell.job)
        CloseHandle(cell.job);
    cell.job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    // If WonderWall dies, Windows kills every application it started.
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(cell.job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT port{};
    port.CompletionKey = reinterpret_cast<PVOID>(static_cast<ULONG_PTR>(index));
    port.CompletionPort = completionPort;
    SetInformationJobObject(cell.job, JobObjectAssociateCompletionPortInformation, &port, sizeof port);

    std::wstring commandLine = cell.command; // CreateProcessW may modify it
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION info{};
    // Start suspended and join the job before the first instruction runs, so
    // no child process can be created outside the job.
    if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &startup,
                        &info)) {
        log(L"cell %d: CreateProcess failed (%lu): %ls", cell.id, GetLastError(),
            cell.command.c_str());
        cell.state = CellState::Exited;
        return;
    }
    AssignProcessToJobObject(cell.job, info.hProcess);
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    if (cell.process)
        CloseHandle(cell.process);
    cell.process = info.hProcess;
    cell.pid = info.dwProcessId;
    cell.state = CellState::Running;
    cell.userStopped = false;
    cell.killAt = 0;
    log(L"cell %d: started pid %lu (%ls)", cell.id, cell.pid, cell.command.c_str());
}

void stopCell(Cell &cell, int index)
{
    cell.userStopped = true;
    cell.restartAt = 0;
    if (cell.state != CellState::Running)
        return;
    EnumWindows(closeJobWindows, index); // polite first
    cell.killAt = GetTickCount64() + 3000;
    log(L"cell %d: stopping", cell.id);
}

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

void onJobMessage(DWORD message, int index)
{
    if (index < 0 || index >= static_cast<int>(cells.size()))
        return;
    Cell &cell = cells[index];
    if (message != JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO || cell.state != CellState::Running)
        return;
    // The cell ends when its last process ends, not when the leader ends:
    // launchers (cmd /c start, updaters) exit while the real app keeps running.
    cell.state = cell.userStopped ? CellState::Stopped : CellState::Exited;
    cell.killAt = 0;
    cell.tiled = nullptr;
    log(L"cell %d: all processes exited", cell.id);
    if (!cell.userStopped && restartPolicy) {
        const int backoff = std::min(1 << std::min(cell.restarts, 5), 30);
        cell.restartAt = GetTickCount64() + static_cast<ULONGLONG>(backoff) * 1000;
        ++cell.restarts;
    }
}

const wchar_t *stateName(CellState state)
{
    switch (state) {
    case CellState::Stopped: return L"stopped";
    case CellState::Running: return L"running";
    case CellState::Exited: return L"exited";
    }
    return L"?";
}

void writeStatus()
{
    if (statusPath.empty())
        return;
    const std::wstring tmp = statusPath + L".tmp";
    FILE *file = nullptr;
    if (_wfopen_s(&file, tmp.c_str(), L"w") != 0 || !file)
        return;
    std::fwprintf(file, L"stoy %ls\n", stoyOn ? L"on" : L"off");
    for (const auto &cell : cells) {
        std::fwprintf(file, L"cell %d %ls pid=%lu window=%p restarts=%d\n", cell.id,
                      stateName(cell.state), cell.pid, static_cast<void *>(cell.tiled),
                      cell.restarts);
    }
    std::fclose(file);
    MoveFileExW(tmp.c_str(), statusPath.c_str(), MOVEFILE_REPLACE_EXISTING); // atomic
}

void onTick()
{
    const ULONGLONG now = GetTickCount64();
    for (size_t i = 0; i < cells.size(); ++i) {
        Cell &cell = cells[i];
        if (cell.killAt && now >= cell.killAt) {
            TerminateJobObject(cell.job, 1);
            cell.killAt = 0;
            log(L"cell %d: forced termination", cell.id);
        }
        if (cell.state == CellState::Exited && cell.restartAt && now >= cell.restartAt) {
            cell.restartAt = 0;
            startCell(cell, static_cast<int>(i));
        }
        if (cell.tiled)
            placeTiled(cell); // safety net in case an event was missed
    }
    raiseStoy();
    writeStatus();
}

bool handleCommand(const std::wstring &line)
{
    wchar_t verb[32] = {};
    wchar_t arg[32] = {};
    swscanf_s(line.c_str(), L"%31ls %31ls", verb, static_cast<unsigned>(_countof(verb)), arg,
              static_cast<unsigned>(_countof(arg)));
    const std::wstring v = verb;
    const std::wstring a = arg;
    if (v == L"stoy") {
        setStoy(a == L"on" || (a == L"toggle" && !stoyOn));
    } else if (v == L"stop" || v == L"start") {
        const int number = _wtoi(arg);
        for (size_t i = 0; i < cells.size(); ++i) {
            if (cells[i].id != number)
                continue;
            if (v == L"stop") {
                stopCell(cells[i], static_cast<int>(i));
            } else {
                cells[i].restarts = 0;
                startCell(cells[i], static_cast<int>(i));
            }
        }
    } else if (v == L"quit") {
        return false;
    }
    writeStatus();
    return true;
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
            log(L"F10: recovery to Admin View requested");
            setStoy(false);
        } else if (wparam == kHotkeyF9) {
            setStoy(!stoyOn);
        }
        return 0;
    case WM_TIMER:
        onTick();
        return 0;
    case kMsgJob:
        onJobMessage(static_cast<DWORD>(wparam), static_cast<int>(lparam));
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

LRESULT CALLBACK stoyProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

int sendCommand(const wchar_t *command)
{
    HWND target = FindWindowW(kControlClass, nullptr);
    if (!target) {
        std::fwprintf(stderr, L"no running spike found\n");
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

void usage()
{
    std::fwprintf(stderr,
                  L"usage: wonderwall-win32-spike --profile FILE.json [--status FILE]\n"
                  L"       wonderwall-win32-spike --send \"stop 2\"\n");
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *profilePath = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--send" && i + 1 < argc)
            return sendCommand(argv[i + 1]);
        if (arg == L"--profile" && i + 1 < argc) {
            profilePath = argv[++i];
        } else if (arg == L"--status" && i + 1 < argc) {
            statusPath = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (!profilePath) {
        usage();
        return 2;
    }
    if (!loadProfile(profilePath))
        return 1;
    restartPolicy = profile.restart;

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
    stoyClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    stoyClass.lpszClassName = kStoyClass;
    RegisterClassW(&stoyClass);
    stoyWindow = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kStoyClass,
                                 L"WonderWall STOY", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                 instance, nullptr);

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
        SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, onWinEvent,
                        0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS),
    };

    for (const auto &layoutCell : profile.layout.cells()) {
        Cell cell;
        cell.id = layoutCell.id;
        if (const ww::AppSpec *app = profile.appForCell(layoutCell.id))
            cell.command = widen(ww::windowsCommandLine(app->command)); // argv, quoted exactly
        cells.push_back(cell);
    }
    for (size_t i = 0; i < cells.size(); ++i)
        startCell(cells[i], static_cast<int>(i));
    log(L"running, work area %ldx%ld at %ld,%ld", area.right - area.left, area.bottom - area.top,
        area.left, area.top);

    SetTimer(controlWindow, kTimerTick, 250, nullptr);
    writeStatus();
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    log(L"shutting down");
    for (auto hook : hooks)
        UnhookWinEvent(hook);
    for (size_t i = 0; i < cells.size(); ++i) {
        cells[i].userStopped = true;
        EnumWindows(closeJobWindows, static_cast<LPARAM>(i));
    }
    Sleep(1500);
    for (auto &cell : cells) {
        if (cell.job) {
            TerminateJobObject(cell.job, 0);
            CloseHandle(cell.job);
        }
        if (cell.process)
            CloseHandle(cell.process);
    }
    PostQueuedCompletionStatus(completionPort, 0, static_cast<ULONG_PTR>(-1), nullptr);
    WaitForSingleObject(thread, 2000);
    for (auto &cell : cells)
        cell.state = CellState::Stopped;
    writeStatus();
    return 0;
}
