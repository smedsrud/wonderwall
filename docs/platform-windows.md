# Windows

## Embed mode (`--embed`, recommended)

Tested on Windows 11. Each app window becomes a child window of a host window
for its cell inside WonderWall's own window (`SetParent`, `WS_CHILD`).

| What | How |
|---|---|
| No frame, border line, shadow or rounded corners | Windows draws none of them on a child window (Windows 11 refuses `DwmSetWindowAttribute` on another program's window) |
| A caption or resize band the app draws itself (Chrome, Edge) | Measured with `WM_NCHITTEST` and left outside the host, which clips it |
| Fullscreen video | Stays in its cell: a child is always clipped to its parent |
| Keyboard | The host gives the focus to its app on a click (`WM_PARENTNOTIFY`, `WM_MOUSEACTIVATE`); the WonderWall window hands it back when activated again |
| An ordinary program | WonderWall's window is in the taskbar and Alt+Tab; no z-order tricks; on exit the windows are handed back to the desktop |
| Risk | Windows joins the input of WonderWall and an embedded app: an app that hangs can stall WonderWall's input |

Without `--embed` the app windows stay top-level and are placed over WonderWall's
window; the rest of this page describes that mode, which embed mode builds on.

## Windows placed over WonderWall

**Question:** Can WonderWall place real, interactive application windows in
grid cells on Windows and start, stop and restart them reliably, using only
Win32?

**Answer so far: yes, on the GitHub Actions Windows desktop with notepad.exe.**
Browsers, DPI scaling and multiple monitors are still to be tested.

| Requirement | Mechanism |
|---|---|
| Window in its cell | WinEvent hooks (show, location change, minimize); frame removed, `SetWindowPos` to the cell. No cross-process `SetParent` |
| App started by a launcher (`cmd /c start`) | Job Object per cell: every descendant is in the job; the cell ends when the job's *last* process ends |
| Nothing escapes the cell | Process is created suspended and assigned to the job before it runs |
| WonderWall crashes | `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`: Windows kills all cell processes |
| Stop / restart / crash loop | Shared `ww::Supervisor`; `WM_CLOSE` to the job's windows, `TerminateJobObject` after 3 s |
| Extra windows and dialogs | Centered and clamped inside the owning cell |
| Scramble / F10 | Topmost no-activate window re-raised on every foreground change; `RegisterHotKey` for F9 (the whole screen) and F10. Cells scrambled in the profile get their own topmost mask each, with their own look, all the time (below Admin View). While the whole screen is scrambled a low-level keyboard hook keeps every key from the apps; 0 .. 4 pick the look (0 static, 1 .. 3 the pictures, 4 the text crawl) |
| Admin View app list | Scrolls with `WM_MOUSEWHEEL`, one row per notch; `win32_admin.ps1` turns the wheel with `win32_probe wheel` |
| Control | `wonderwall --send "stop 2"` (WM_COPYDATA); atomically written status file |
| Broken profile | Never a black screen: falls back to the last profile that loaded (`<profile>.last-good`), else a safe default (one empty cell); the status file's first line says `profile last-good` / `profile default` and why |

Layout and apps come from a WonderWall profile (`--profile`). Each app is an
argv list; the core turns it into a correctly quoted Windows command line.

Runtime: `kernel32`, `user32`, `gdi32` and a statically linked C runtime.

```powershell
cmake -S . -B build
cmake --build build --config Release
./tests/e2e/win32_test.ps1 -Spike build/Release/wonderwall.exe -Probe build/Release/win32_probe.exe
```

## Other

- **One WonderWall per session**: a named mutex (`Local\WonderWall.Running`); a second start brings the running one forward and exits with 3. A restart (Save, a changed profile) releases it first.
- **Browsers**: `settings.json` names `chrome.exe`, found like Win+R does (PATH, then the App Paths registry, per user and per machine). `start.cmd` uses `settings-edge.json` when Chrome is not installed.
- **Unsigned program**: Smart App Control / WDAC may block `wonderwall.exe` until it is signed or allowed.
