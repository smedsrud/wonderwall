# Windows: WonderWall as the shell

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

For production WonderWall would be registered with Shell Launcher (Windows
Enterprise/IoT) instead of `explorer.exe`.
