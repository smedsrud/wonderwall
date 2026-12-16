# WonderWall

WonderWall is a native, fullscreen multi-window workspace for a dedicated display. It arranges selected external applications in configurable screen cells and provides an administration view for layouts and profiles.

## Project status

**Early development / proof of concept.** Window placement, process supervision, scramble and F10 are working on Ubuntu (X11, tested in Xvfb) and Windows (tested on the CI desktop). They are not yet tested on target hardware or with browsers.

## Product goals

- Native desktop application; no browser-based UI, iframe, or embedded web engine.
- One shared C++ codebase for Windows and Ubuntu Linux. macOS is used for development and feasibility testing, not as a production target.
- Configurable grid layouts with adjustable rows and columns, merged cells, and draggable dividers.
- Per-cell application selection, launch, and a dedicated stop action.
- JSON files for profiles and settings; no database.
- Fullscreen kiosk operation with a global visual-noise privacy mask and an F10 recovery path to Admin View.
- Prioritize reliability, low resource use, intuitive operation, and few dependencies.

## Technology direction

WonderWall owns the session instead of asking another desktop for permission:

- **Ubuntu:** WonderWall is the X11 window manager ([docs](docs/platform-x11.md)). Runtime: libc, libX11, Xorg.
- **Windows:** WonderWall is the shell; each cell runs in a Job Object ([docs](docs/platform-windows.md)). Runtime: Windows only.
- **macOS:** development platform: Admin View in a window, apps placed through the Accessibility API ([docs](docs/platform-macos.md)). A product target later.
- **Core** (`src/core`): layout, profiles, strict JSON, command lines and the cell supervisor (start/stop/restart, back-off, crash-loop guard, control protocol). C++20 standard library only.

No Qt, no toolkit and no third-party libraries in the product. CMake is a build tool only.
The original Qt shell is kept as an optional development POC (`-DWONDERWALL_QT_SHELL=ON`, target `wonderwall-qt-shell`).

## Important platform constraint

Placing a real, interactive window owned by another process inside a WonderWall cell is not a portable Qt feature. Windows, macOS, and Linux Wayland have different restrictions. In particular, standard Wayland does not provide a general mechanism for arbitrary applications to be reparented into another application's window.

The project will validate each platform approach before claiming that external windows can be embedded. Screenshot mirroring is not an acceptable substitute for the intended interaction model.

## Configuration

- **Profile** (`--profile profile.json`): grid layout and which app runs in each cell. A broken profile falls back to the last one that worked, never to a black screen.
- **Settings** (`settings.json` next to the profile, or `--settings`): the app catalog — the allowlist Admin View chooses from. With `"allowCustomCommands": false` only catalog apps can run. A broken settings file fails closed.

```json
{ "version": 1, "allowCustomCommands": false,
  "apps": [ { "id": "browser", "name": "Browser",
              "command": ["firefox", "--kiosk", "--profile", "/var/lib/wonderwall/ff-cell1"] } ] }
```

**Scramble** (privacy mask), two ways:

- **The whole screen: F9**, whatever the cells are set to; F9 again turns it off. While it is on, the keys **0** .. **4** pick the look (5 .. 9 do nothing). From a terminal: `scramble on`, `scramble on v2`, `scramble off`.
- **Single cells**, each with its own look, all the time: in Admin View select the cell, click **Scramble this cell** until it shows the look (off, static, v1, v2, v3, v4), and **Save**. From a terminal: `config scramble CELL v2` (`off` to show it again). The cell stays covered, above its app, until it is set to off; the rest of the wall stays visible and usable.

The looks: **static** is TV static; **v1**, **v2** and **v3** show `scramble-v1.png`, `scramble-v2.png` and `scramble-v3.png` from the folder of the profile, scaled to cover the screen or the cell (cut off at the edges, never stretched); **v4** is a text crawl: the text of `scramble-v4.txt` runs up and away into the distance over a field of stars (paragraphs separated by empty lines; without the file a built-in text). Files are read each time a mask is made, so a replaced one shows the next time; a missing or broken picture gives a built-in broken screen, never the apps. `stoy` is an old name for the scramble command.





**Logo**: `logo.png` next to the profile is shown in every cell without an app. It is an ordinary file, not built into the program: replace it, or run `wonderwall --profile P config logo our-logo.png`, and a running WonderWall shows the new one within a few seconds without restarting the apps. PNG only (WonderWall decodes PNG itself, with no libraries); export an SVG logo as PNG first.

Built-in apps are drawn by WonderWall itself, with no process to start:

- `["wonderwall:clock"]`: the date and the time here and in UTC (Zulu).
- `["wonderwall:rss", URL, ...]`: news from one or more RSS or Atom feeds (`https://...` or `file://...`). In a low or narrow cell it is a ticker scrolling the headlines; in a bigger cell it is a carousel showing one story at a time (headline, summary, time) and sliding on every 9 seconds. Feeds refresh every 10 minutes; when a fetch fails the stories already shown stay up. Ubuntu fetches with `curl`, Windows with WinHTTP, macOS with NSURLSession.

Two cells with the same browser need separate profile directories (`--user-data-dir=` for Chrome/Edge, `--profile` for Firefox); WonderWall logs a warning otherwise.

## Build

The core and its tests need only CMake and a C++20 compiler, on Linux, Windows and macOS.
On Ubuntu with `libx11-dev`, and on Windows, the same build also produces the `wonderwall` shell:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

End-to-end tests per platform: see [Ubuntu](docs/platform-x11.md) and [Windows](docs/platform-windows.md).

## Delivery (USB stick)

`cmake --install build --prefix /path/to/WonderWall` makes one folder with the program, the profile, the app catalog, `logo.png`, the scramble pictures and text and a start script. The files come from [package/](package/README.md): put your own `logo.png` and `scramble-v1.png` .. `scramble-v3.png` in `package/common/`.

## Documentation

- [Remote administration over SSH (`wonderwall config`)](docs/remote-administration.md)
- [Architecture and implementation plan](docs/architecture.md)
- [Requirements and platform constraints](docs/requirements-and-platform-constraints.md)

## Current milestone

Establish a buildable native shell and document the platform integration risks. The layout editor and genuine external-window integration will be implemented and validated as separate milestones.
