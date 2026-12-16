# Architecture and implementation plan

## Principles

1. Keep the shared application core platform-independent.
2. Isolate operating-system window management behind explicit platform adapters.
3. Keep configuration in versioned JSON files; do not introduce a database.
4. Keep dependencies limited to C++20, Qt 6 Core/Gui/Widgets, CMake, and platform APIs required for integration.
5. Do not use screenshot capture as a substitute for an interactive external window.

## Proposed modules

- **Application shell:** startup, shutdown, fullscreen mode, Admin View, F10 recovery.
- **Layout model:** rows, columns, cell geometry, merged regions, divider weights, validation.
- **Profile store:** versioned JSON serialization, loading, saving, safe defaults.
- **Process manager:** launch and terminate selected applications; track process lifetime and errors.
- **Window integration interface:** map an external application's native window to a cell where the operating system supports it.
- **Platform adapters:** macOS feasibility adapter, Windows HWND adapter, and a Linux/Wayland strategy validated against the chosen kiosk session.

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
