# Ubuntu (X11)

## In a desktop: embed mode

When a desktop runs (GNOME, KDE Plasma, Xfce; on Xorg or Wayland), or with
`--embed`, WonderWall opens one ordinary window (fullscreen, closable, in
Alt+Tab) and is the window manager *inside* it. Tested in CI with openbox
standing in for GNOME, with xterm, Chrome and Firefox.

| What | How |
|---|---|
| Which windows | Only those whose `_NET_WM_PID` belongs to a cell's process tree, or to its session (every cell app starts its own session; a helper left behind by D-Bus activation or a daemon, such as `gnome-terminal-server`, keeps it); the user's own windows are never touched |
| GNOME apps (Terminal, Files, Maps) | Started as `dbus-run-session -- APP`: in a D-Bus session of their own they open a new window instead of handing over to an instance already running in the desktop; `GDK_BACKEND=x11` keeps them X11 apps under Wayland too |
| Taking a window | ICCCM withdrawal first (unmap, wait until the desktop's manager has put it back on the root), then `XReparentWindow` into WonderWall's window; inside it WonderWall has `SubstructureRedirect` and places it like on a screen of its own |
| WonderWall dies | The windows are in the save set: the X server gives them back to the desktop |
| Keys | F10 / F9 while WonderWall has the keyboard |
| Wayland desktops | Through Xwayland. WonderWall starts the cells' apps without `WAYLAND_DISPLAY` and with `GDK_BACKEND=x11`, `QT_QPA_PLATFORM=xcb`, `SDL_VIDEODRIVER=x11`, `ELECTRON_OZONE_PLATFORM_HINT=x11`, `XDG_SESSION_TYPE=x11`, so Chromium, Firefox, KDE (Qt), GTK and Electron apps open X11 windows that can go into the cells, whatever the catalog says |
| Log | The first lines name the desktop (`a desktop runs with KWin: ... embed mode`) |

Without a desktop WonderWall is the window manager of the whole screen, as
described below. `install.sh` (sudo) adds a login session for that.

## Text

The clock and the news are drawn from a TrueType font on the system
(DejaVu Sans Mono; `WONDERWALL_FONT=FILE` to choose) by WonderWall's own
rasterizer in `core/ui/truetype` (no FreeType, no Xft), anti-aliased and
blended into the wall. The font is looked for by file name under
`/usr/share/fonts` and `/usr/local/share/fonts`, so Ubuntu's, Fedora's and
Arch's folders all work (DejaVu Sans Mono, Ubuntu Mono, Liberation Mono,
Noto Sans Mono, Adwaita Mono, FreeMono, in that order).

Admin View uses the X core fonts when the X server has the Unicode fixed font
(`xfonts-base` on Ubuntu). Without it, as in Xwayland on a Fedora desktop,
Admin View is drawn with the TrueType font as well: nothing has to be installed.
Admin View is drawn again only when what it shows changes, and pointer
moves already queued count as one, so it keeps up with the mouse also when
each text is a round trip to the X server.

## Other distributions

| What | How |
|---|---|
| Chromium's program name | A catalog's `chromium` also starts `chromium-browser` (Fedora) when `chromium` is not there, and the other way round; likewise `google-chrome` / `google-chrome-stable`, `microsoft-edge` / `microsoft-edge-stable`, `brave-browser` / `brave`, `firefox` / `firefox-esr` |
| Chromium in a Wayland desktop | The delivered catalog also starts Chromium with `--ozone-platform=x11` (WonderWall's environment, see embed mode, does the same for any catalog) |

## The whole screen: WonderWall as the window manager

**Question:** Can WonderWall own the Ubuntu session as the window manager and
place real, interactive application windows in grid cells, with no dependency
beyond libc and libX11?

**Answer so far: yes, in a virtual X server (Xvfb).** It still has to be
confirmed on the target machine with the real applications.

## Why a window manager

Under Wayland, and as a normal X11 client, an application may not move other
applications' windows. A window manager may: with `SubstructureRedirect` on
the root window, every new top-level window is handed to WonderWall before it
appears. There is nothing to work around. WonderWall simply is the session.

## What it does

| Requirement | Mechanism |
|---|---|
| Window in its cell | `MapRequest` / `ConfigureRequest` are redirected to us; we set the geometry |
| App opens window from a child process | `_NET_WM_PID`, then walk `/proc/<pid>/stat` up to the cell's process |
| Extra windows and dialogs | Floating, centered and clamped inside the owning cell |
| App asks for fullscreen (a video's fullscreen button) | Granted inside the cell: `_NET_WM_STATE_FULLSCREEN` is set on the window (WonderWall announces it in `_NET_SUPPORTED`), so the page goes fullscreen, but the window fills its cell, never the screen |
| App moves or resizes itself | Request is ignored; cell geometry is re-applied |
| Stop / start / crash restart | Shared `ww::Supervisor` (states, back-off, crash-loop guard); own process group per cell, `/proc` tree tracking with start time (PID-reuse safe), `PR_SET_CHILD_SUBREAPER`, SIGTERM then SIGKILL after 3 s, exponential back-off |
| Process escapes with `setsid()` | Still killed: ownership is tracked by ancestry, not by process group |
| Scramble | Opaque override-redirect window, kept on top of every newly mapped window |
| F10 recovery | `XGrabKey` on the root window (works with NumLock/CapsLock) |
| Admin/test control | Line-based FIFO (`start N`, `stop N`, `scramble on|off|toggle [static|v1 .. v4]`, `quit`) and an atomically written status file |
| Broken profile | Never a black screen: falls back to the last profile that loaded (`<profile>.last-good`), else a safe default (one empty cell); the status file's first line says `profile last-good` / `profile default` and why |

Layout and applications come from a WonderWall profile (`--profile`), parsed
by the shared core in `src/core`. Each app is an argv list, so nothing is
split or expanded by a shell. F9 toggles scramble of the whole screen in WonderWall only (0 .. 4 then pick the look). Cells scrambled in the profile (Admin View or `config scramble CELL LOOK`) get their own override-redirect mask each, with their own look, all the time, below Admin View.

## Admin View

F10 opens Admin View; it also opens by itself when the profile could not be
used. Opened while the whole screen is scrambled it first only asks (Enter
opens it, Esc keeps the screen scrambled), and closing it returns to the mode
it was opened in; Save restarts WonderWall with `--scrambled LOOK` then.
"Quit WonderWall" (pressed twice) stops WonderWall and its apps. It is an override-redirect window above all cells,
painted from the core's `ww::AdminView` display list with core X fonts
(`xfonts-base`; the Unicode fixed font if present, else Latin-1). Save writes
the profile atomically, stops every cell and restarts WonderWall with the new
layout. The mouse wheel (buttons 4 and 5) scrolls a long app list.
`tests/e2e/x11_admin.sh` drives it with real clicks, keys and wheel turns.

## Runtime dependencies

`libc`, `libX11` (and its own `libxcb`, `libXau`, `libXdmcp`), an X server
(`xserver-xorg`) and its fonts (`xfonts-base`). The news app fetches feeds with
`curl`; its big text uses a scalable monospace core font when the X server has
one (`xfonts-scalable`), else the largest fixed font. libstdc++ is linked statically.

## Build and test

```sh
sudo apt-get install cmake ninja-build libx11-dev xvfb xterm x11-utils xdotool
cmake -S . -B build -G Ninja -DWONDERWALL_E2E=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

The test starts Xvfb, checks that an invalid profile is rejected before
anything starts, then runs WonderWall with a three-cell profile (one of them a
launcher script that opens two windows from child processes and a `setsid`
helper) and checks placement, containment, scramble stacking, F10, stop/start,
crash restart, process-tree stop and clean shutdown.

## Try it by hand

In a Linux VM (on a Mac: UTM with Ubuntu Server for ARM), install `xinit
xserver-xorg xterm`, then on a text console:

```sh
startx ./build/wonderwall --profile my-profile.json --control /tmp/ww --
```

## Known gaps before production

- Per-cell **cgroup** (cgroup v2, `cgroup.kill`) would close the last race:
  a process that both escapes and outlives its parent within 250 ms.
- No EWMH beyond what is needed (`_NET_SUPPORTED`, `_NET_ACTIVE_WINDOW` etc.).
  Some applications may want more.
- Not yet tested with Chromium/Firefox, multi-monitor, HiDPI or input methods.
- X11 risk: Ubuntu 26.04 dropped the GNOME Xorg session, but the X.Org server
  is still in the archive. Keep the platform layer replaceable.
