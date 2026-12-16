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
        INPUT input[2] = {};
        input[0].type = input[1].type = INPUT_KEYBOARD;
        input[0].ki.wVk = input[1].ki.wVk = static_cast<WORD>(
            std::wcscmp(argv[2], L"F10") == 0 ? VK_F10 : VK_F9);
        input[1].ki.dwFlags = KEYEVENTF_KEYUP;
        return SendInput(2, input, sizeof(INPUT)) == 2 ? 0 : 1;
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
