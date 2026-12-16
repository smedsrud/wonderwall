// Test helper for the Windows end-to-end test: inspects and pokes at windows the way a
// user or a misbehaving application would. Not part of WonderWall.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>

namespace {
struct Search { const wchar_t *needle; HWND found; int count; };

BOOL CALLBACK findByTitle(HWND hwnd, LPARAM lparam)
{
    auto *search = reinterpret_cast<Search *>(lparam);
    wchar_t title[512] = {};
    if (!IsWindowVisible(hwnd) || !GetWindowTextW(hwnd, title, 512))
        return TRUE;
    if (std::wcsstr(title, search->needle)) {
        if (!search->found)
            search->found = hwnd;
        ++search->count;
    }
    return TRUE;
}

HWND find(const wchar_t *needle, int *count = nullptr)
{
    Search search{needle, nullptr, 0};
    EnumWindows(findByTitle, reinterpret_cast<LPARAM>(&search));
    if (count)
        *count = search.count;
    return search.found;
}

BOOL CALLBACK firstVisible(HWND hwnd, LPARAM lparam)
{
    RECT r{};
    wchar_t title[512] = {};
    if (IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) && r.right > r.left &&
        r.bottom > r.top && GetWindowTextW(hwnd, title, 512)) {
        *reinterpret_cast<HWND *>(lparam) = hwnd;
        return FALSE;
    }
    return TRUE;
}
}

int wmain(int argc, wchar_t **argv)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2)
        return 2;
    const std::wstring cmd = argv[1];
    if (cmd == L"workarea") {
        RECT r{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
        std::wprintf(L"%ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom);
        return 0;
    }
    if (cmd == L"top") { // z-order: EnumWindows walks top to bottom
        HWND hwnd = nullptr;
        EnumWindows(firstVisible, reinterpret_cast<LPARAM>(&hwnd));
        wchar_t title[512] = {};
        if (hwnd)
            GetWindowTextW(hwnd, title, 512);
        std::wprintf(L"%ls\n", title);
        return 0;
    }
    if (cmd == L"key" && argc == 3) {
        const std::wstring name = argv[2];
        WORD vk = name == L"F10" ? VK_F10 : name == L"F9" ? VK_F9 : name == L"Escape" ? VK_ESCAPE
                  : name == L"Left" ? VK_LEFT : name == L"Right" ? VK_RIGHT : name == L"Up" ? VK_UP
                  : name == L"Down" ? VK_DOWN : 0;
        if (!vk && name.size() == 1)
            vk = static_cast<WORD>(VkKeyScanW(name[0]) & 0xFF);
        if (!vk)
            return 2;
        INPUT input[2] = {};
        input[0].type = input[1].type = INPUT_KEYBOARD;
        input[0].ki.wVk = input[1].ki.wVk = vk;
        input[1].ki.dwFlags = KEYEVENTF_KEYUP;
        return SendInput(2, input, sizeof(INPUT)) == 2 ? 0 : 1;
    }
    const auto mouse = [](int x, int y, DWORD flags) {
        SetCursorPos(x, y);
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = flags;
        SendInput(1, &input, sizeof(INPUT));
        Sleep(60);
    };
    if (cmd == L"click" && argc == 4) { // real left click at screen x y
        const int x = _wtoi(argv[2]), y = _wtoi(argv[3]);
        mouse(x, y, MOUSEEVENTF_LEFTDOWN);
        mouse(x, y, MOUSEEVENTF_LEFTUP);
        return 0;
    }
    if (cmd == L"drag" && argc == 6) { // press at x1 y1, move in steps, release at x2 y2
        const int x1 = _wtoi(argv[2]), y1 = _wtoi(argv[3]), x2 = _wtoi(argv[4]), y2 = _wtoi(argv[5]);
        mouse(x1, y1, MOUSEEVENTF_LEFTDOWN);
        for (int i = 1; i <= 5; ++i)
            mouse(x1 + (x2 - x1) * i / 5, y1 + (y2 - y1) * i / 5, MOUSEEVENTF_MOVE);
        mouse(x2, y2, MOUSEEVENTF_LEFTUP);
        return 0;
    }
    if (cmd == L"popup" && argc == 3) { // a topmost window that raises itself every second, like a notification
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        wc.lpszClassName = L"WwProbePopup";
        RegisterClassW(&wc);
        HWND popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"sneaky popup",
                                     WS_POPUP | WS_VISIBLE, 100, 100, 300, 200, nullptr, nullptr,
                                     wc.hInstance, nullptr);
        const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(_wtoi(argv[2])) * 1000;
        while (GetTickCount64() < end) {
            SetWindowPos(popup, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            for (int i = 0; i < 10; ++i) {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                    DispatchMessageW(&msg);
                Sleep(100);
            }
        }
        DestroyWindow(popup);
        return 0;
    }
    if (cmd == L"type" && argc == 3) { // type text into whatever has focus
        for (const wchar_t *p = argv[2]; *p; ++p) {
            INPUT input[2] = {};
            input[0].type = input[1].type = INPUT_KEYBOARD;
            input[0].ki.wScan = input[1].ki.wScan = *p;
            input[0].ki.dwFlags = KEYEVENTF_UNICODE;
            input[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            SendInput(2, input, sizeof(INPUT));
            Sleep(20);
        }
        return 0;
    }
    if (argc < 3)
        return 2;
    int count = 0;
    HWND hwnd = find(argv[2], &count);
    if (cmd == L"count") {
        std::wprintf(L"%d\n", count);
        return 0;
    }
    if (!hwnd) {
        std::wprintf(L"none\n");
        return 1;
    }
    if (cmd == L"rect") {
        RECT r{};
        GetWindowRect(hwnd, &r);
        std::wprintf(L"%ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom);
    } else if (cmd == L"pid") {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        std::wprintf(L"%lu\n", pid);
    } else if (cmd == L"move" && argc == 7) {
        SetWindowPos(hwnd, nullptr, _wtoi(argv[3]), _wtoi(argv[4]), _wtoi(argv[5]),
                     _wtoi(argv[6]), SWP_NOZORDER | SWP_NOACTIVATE);
    } else if (cmd == L"maximize") {
        ShowWindow(hwnd, SW_MAXIMIZE);
    } else if (cmd == L"minimize") {
        ShowWindow(hwnd, SW_MINIMIZE);
    } else if (cmd == L"topmost") {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    } else {
        return 2;
    }
    return 0;
}
