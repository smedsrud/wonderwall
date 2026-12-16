# Spike: WonderWall as the Windows shell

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
| STOY / F10 | Topmost no-activate window re-raised on every foreground change; `RegisterHotKey` |
| Control | `wonderwall-win32-spike --send "stop 2"` (WM_COPYDATA); atomically written status file |

Layout and apps come from a WonderWall profile (`--profile`). Each app is an
argv list; the core turns it into a correctly quoted Windows command line.

Runtime: `kernel32`, `user32`, `gdi32` and a statically linked C runtime.

```powershell
cmake -S spikes/win32-shell -B build-win32
cmake --build build-win32 --config Release
./spikes/win32-shell/test_windows.ps1 -Spike build-win32/Release/wonderwall-win32-spike.exe -Probe build-win32/Release/ww-probe.exe
```

For production the spike would be registered with Shell Launcher (Windows
Enterprise/IoT) instead of `explorer.exe`.
