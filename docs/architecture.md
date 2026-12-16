# Architecture and implementation plan

## Principles

1. Keep the shared application core platform-independent.
2. Isolate operating-system window management behind explicit platform adapters.
3. Keep configuration in versioned JSON files; do not introduce a database.
4. Keep dependencies limited to the C++20 standard library and the operating system's own APIs (Win32; libX11 on Ubuntu). No toolkit and no third-party libraries in the product; CMake is a build tool only.
5. Do not use screenshot capture as a substitute for an interactive external window.
6. Own the session rather than fight it: WonderWall is the window manager on Ubuntu (X11) and the shell on Windows. Never reparent another process's window across processes.

## Proposed modules

- **Application shell:** startup, shutdown, fullscreen mode, Admin View, F10 recovery.
- **Layout model:** rows, columns, cell geometry, merged regions, divider weights, validation.
- **Profile store:** versioned JSON serialization, loading, saving, safe defaults.
- **Process manager:** launch and terminate selected applications; track process lifetime and errors.
- **Window integration interface:** map an external application's native window to a cell where the operating system supports it.
- **Platform adapters:** Ubuntu X11 window manager (`src/platform/x11`), Windows shell with Job Objects (`src/platform/win32`), later a macOS Accessibility adapter. Wayland stays possible behind the same interface (a wlroots-based compositor), but is not planned while Xorg is available.

## Suggested repository structure

```text
src/
  main.cpp
  main_window.h
  main_window.cpp
  core/
    layout/
    profiles/
    processes/
    windows/
  platform/
    macos/
    windows/
    linux/
tests/
docs/
```

Directories will be added when their first implementation is introduced; avoid empty scaffolding without code.

## Milestones

1. **Native shell:** buildable Qt Widgets application and project documentation.
2. **Layout engine:** grid model, merge/split, divider resizing, JSON profile persistence, unit tests.
3. **Admin View:** edit and save layouts; choose an application per cell; clear launch/stop controls.
4. **Process lifecycle:** reliable launch, process tracking, stop, restart and error reporting.
5. **Platform feasibility:** prove real interactive window placement on each target OS before integrating it into the product.
6. **Kiosk hardening:** controlled Ubuntu session, fullscreen startup, recovery path, process supervision and offline installation.
7. **Packaging:** reproducible Windows and Ubuntu builds, with pinned Qt runtime dependencies.

## Engineering rule

A feature is not complete merely because its UI control exists. It must perform the advertised action, report failures, and have a documented test on the target platform.
