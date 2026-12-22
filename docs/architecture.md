# Architecture

## Principles

1. Keep the shared application core platform-independent.
2. Isolate operating-system window management behind explicit platform adapters.
3. Keep configuration in versioned JSON files; do not introduce a database.
4. Keep dependencies limited to the C++20 standard library and the operating system's own APIs (Win32; libX11 on Ubuntu). No toolkit and no third-party libraries in the product; CMake is a build tool only.
5. Do not use screenshot capture as a substitute for an interactive external window.
6. Own the session rather than fight it: WonderWall is the window manager on Ubuntu (X11) and the shell on Windows. Never reparent another process's window across processes.

## Modules

- **Core** (`src/core`, C++20 standard library only, the same on every platform):
  - `layout`: rows, columns, merged cells, divider weights, validation; `fit`: fitting the grid to videos and applet wishes by the wall's level (Brick Wall, Adaptive Wall, Shape Shifter).
  - `json`: strict parser and writer; `profile`, `settings`: the layout and the catalog (the allowlist); `storage`: atomic profile saves with a last-good copy.
  - `supervisor`: start, stop and restart of every cell, back-off, crash-loop guard, the live-command protocol; `process`: command lines (Windows quoting).
  - `applet`: HTML applets in `apps/`, their approval hash, the copy that runs and the browser flags that isolate it (no network, or only the hosts the source names).
  - `admin`: Admin View, drawn as a display list; `cli`: `wonderwall config` for SSH.
  - `feed`: RSS/Atom parser, HLS playlists and the stream test (`hls`), and `Fetcher`, what the platform fetches for (the news, the stream test); `image`: PNG decoder and the scramble looks; `ui`: the built-in tools (clock, countdown, incidents, globe, news), which of them a cell shows and when it is drawn again (`builtin`), the wall's typography and a TrueType rasterizer.
  - `log`: the log file, change log and watchdog.
- **File access** (`src/platform/fs`): atomic writes and safe reads, POSIX or Win32.
- **Platform shells** (`src/platform`): `x11` (window manager of the screen, or a window holding its cells inside a desktop), `win32` (cells as child windows, Job Objects), `macos` (development platform: Accessibility placement, WebKit for web cells).

Security design: [security.md](security.md).

## Repository structure

```text
src/core/        the platform-independent core (above)
src/platform/    x11, win32, macos and fs
tests/           core tests, fuzzers, end-to-end tests (Xvfb, Windows desktop)
package/         what is delivered per platform (catalogs, profiles, start scripts, install.sh)
docs/            this documentation
test-applets/    applets and catalogs for testing sizes and typography
```

## Engineering rule

A feature is not complete merely because its UI control exists. It must perform the advertised action, report failures, and have a documented test on the target platform.
