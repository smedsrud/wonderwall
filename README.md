# WonderWall

[![Shamelessly Vibe Coded](https://img.shields.io/badge/shamelessly-vibe%20coded-ff69b4)](https://vibecoded.fyi/)

WonderWall is a native, fullscreen multi-window workspace. It shows selected external applications (browsers, programs) in configurable screen cells, with a built-in clock, news, a logo and a privacy scramble, and an administration view for the layout.

## Project status

**Before alpha.** Tested on Windows 11 (embed mode: no frames, fullscreen video in its cell), on Ubuntu in CI (Xvfb, with and without a desktop window manager) and on the development Mac. Every build is tested end to end in CI on Windows and Ubuntu with real browsers. Open before alpha: code signing on Windows, testing on the target machines.

What the user sees and can do is in the delivered [README.txt](package/common/README.txt) and in `wonderwall --help`.

## Product goals

- Native desktop application; no browser-based UI or iframe. Web content runs in real browsers in the cells (on the Mac in WonderWall's own WebKit view).
- One shared C++ codebase for Windows and Ubuntu Linux. macOS is used for development and feasibility testing, not as a production target.
- Configurable grid layouts with adjustable rows and columns, merged cells, and draggable dividers that snap to even parts of the screen and to 16:9 cells; one button makes a cell 16:9.
- Per-cell application selection, launch, and a dedicated stop action.
- JSON files for profiles and settings; no database.
- Fullscreen kiosk operation with a global visual-noise privacy mask and an F10 recovery path to Admin View.
- Prioritize reliability, low resource use, intuitive operation, and few dependencies.

## Technology direction

WonderWall is an ordinary program the user starts and stops: one window filling the screen, with the app windows of its cells inside it. It does not take over the operating system.

- **Windows** ([docs](docs/platform-windows.md)): with `--embed` each app window becomes a child window of its cell inside WonderWall's window, so Windows draws no frame, border, shadow or rounded corners and fullscreen video stays in its cell. Each cell runs in a Job Object. Runtime: Windows only.
- **Ubuntu** ([docs](docs/platform-x11.md)): in a desktop (GNOME, Xfce, KDE on Xorg) WonderWall is one window and the window manager *inside* it (embed mode); without a desktop it is the X11 window manager of the whole screen, optionally as its own login session (`install.sh`). Runtime: libc, libX11, Xorg. Big text uses a TrueType font already on the system, drawn by WonderWall's own rasterizer.
- **macOS** ([docs](docs/platform-macos.md)): development platform: Admin View in a window, apps placed over it through the Accessibility API (macOS lets no program hold another program's windows). A product target later.
- **One WonderWall at a time** per user session; a second start exits with 3. `--version` (also in Admin View and the log) names the CI run, branch and commit.
- **Core** (`src/core`): layout, profiles, strict JSON, command lines and the cell supervisor (start/stop/restart, back-off, crash-loop guard, control protocol). C++20 standard library only.

No toolkit and no third-party libraries in the product. CMake is a build tool only.

## Important platform constraint

Holding another program's window inside WonderWall's window works on Windows (`SetParent`) and X11 (`XReparentWindow`, also under Xwayland for X11 apps). macOS and native Wayland apps do not allow it: on macOS windows are placed over WonderWall instead; on Ubuntu with Wayland, apps must run as X11 apps (Chromium: `--ozone-platform=x11`). Screenshot mirroring is not an acceptable substitute for the intended interaction model.

## Configuration

- **Profile** (`--profile profile.json`): grid layout and which app runs in each cell. A broken profile falls back to the last one that worked, never to a black screen.
- **Settings** (`settings.json` next to the profile, or `--settings`): the app catalog — the allowlist Admin View chooses from. With `"allowCustomCommands": false` only catalog apps can run. A broken settings file fails closed.
- **Applets** (`apps/` next to the settings, not the profile): see below.

Where the files are depends on how WonderWall is started:

| Started with | `profile.json`, `wonderwall.log` (the layout; Admin View saves it) | `settings.json` and `apps/` (the catalog and the applets: the allowlist) |
|---|---|---|
| `start.sh` / `start.cmd`, or `wonderwall --profile …` (a folder on disk or a USB stick; Windows, Mac, Ubuntu) | the WonderWall folder | the WonderWall folder (`--settings` elsewhere: next to that file) |
| The Ubuntu login session (`sudo ./install.sh`, then `session.sh`) | `~/.config/wonderwall/`, the user's own | `/opt/WonderWall/`, owned by root: the screen's user cannot change them |

`logo.png` and the scramble pictures are read next to the profile; the session copies the delivered ones to `~/.config/wonderwall/` the first time, so they can be changed there. The applets stay next to `settings.json`, so that where the catalog is locked down (the session), they are too.

```json
{ "version": 1, "allowCustomCommands": false,
  "apps": [ { "id": "browser", "name": "Browser", "group": "Web",
              "command": ["firefox", "--kiosk", "--profile", "/var/lib/wonderwall/ff-cell1"] } ] }
```

`"group"` is optional: with groups, Admin View shows a tab per group above its app list (apps without a group under *Other*). A list longer than the panel scrolls with the mouse wheel (or two fingers on a Mac trackpad); selecting a cell scrolls to its app.

Admin View (**F10**) opens with a **PIN** of four digits, chosen the first time (or with `wonderwall --profile P config pin`; `config pin reset` forgets it; `"adminPin": false` in `settings.json` turns it off).

With `"allowCatalogEdit": true` in `settings.json` (off by default) the catalog can also be edited in Admin View, one source at a time: **Edit sources** (beside the Application heading) turns the app list (same tabs and scrolling) into the way into the catalog. A click on a source opens it in an editor over the layout preview, where its **name**, its **address** (a web page's URL, a feed's URL or URLs, a program's path) and its **group** (its tab) can be changed (**Cmd+V** on the Mac, **Ctrl+V** on Windows and Linux pastes into a field, line breaks as spaces); a new source (**+ New source**, in place of *(none)*) also gets its **type**: web page, news feed, program or clock. The ID and the command are WonderWall's: the ID is made from the name once and never changes, and the command is built from the address — an edit changes only the address in it (a program keeps its wrappers such as `env` and its arguments), and a new web page gets the browser and flags of the catalog's first web page, with its own `--user-data-dir`. **Save source** writes `settings.json` atomically without restarting the wall; cells running a changed source restart on the next **Save**. Sources in use cannot be deleted. `"allowCatalogEdit": false` removes the button, so the catalog stays a file-only allowlist; a broken settings file also turns it off.

**Scramble** (privacy mask), two ways:

- **The whole screen: F9**, whatever the cells are set to; F9 again turns it off. While it is on, the keys **0** .. **4** pick the look (5 .. 9 do nothing). From a terminal: `scramble on`, `scramble on v2`, `scramble off`.
- **Single cells**, each with its own look, all the time: in Admin View select the cell, click **Scramble** until it shows the look (off, static, v1, v2, v3, v4), and **Save**. From a terminal: `config scramble CELL v2` (`off` to show it again). The cell stays covered, above its app, until it is set to off; the rest of the wall stays visible and usable.

The looks: **static** is TV static; **v1**, **v2** and **v3** show `scramble-v1.png`, `scramble-v2.png` and `scramble-v3.png` from the folder of the profile, scaled to cover the screen or the cell (cut off at the edges, never stretched); **v4** is a text crawl: the text of `scramble-v4.txt` runs up and away into the distance over a field of stars (paragraphs separated by empty lines; without the file a built-in text). Files are read each time a mask is made, so a replaced one shows the next time; a missing or broken picture gives a built-in broken screen, never the apps. `stoy` is an old name for the scramble command.





**Logo**: `logo.png` next to the profile is shown in every cell without an app. It is an ordinary file, not built into the program: replace it, or run `wonderwall --profile P config logo our-logo.png`, and a running WonderWall shows the new one within a few seconds without restarting the apps. PNG only (WonderWall decodes PNG itself, with no libraries); export an SVG logo as PNG first.

Built-in apps are drawn by WonderWall itself, with no process to start:

- `["wonderwall:clock"]`: the date and the time here and in UTC (Zulu). `["wonderwall:clock", "tenths"]` shows tenths of a second too.
- `["wonderwall:countdown", "2026-12-24 18:00"]`: hours, minutes, seconds and hundredths to that time (local; also `24.12.2026 18:00`, a date alone for its midnight, or `18:00` for the next time the clock shows it). The digits turn from white through yellow to red as the time runs out (over the last hour, or from the start if it is shorter) and stop at `00:00:00,00`. In Admin View's source editor it is the type *Countdown*, its address the time.
- `["wonderwall:incidents"]`: a "days without incidents" sign, with a yellow sticky note over its number on which someone has written 0. A joke: it does not count.
- `["wonderwall:globe", OPTION, ...]`: the Earth seen from space, drawn as lines (coastlines, dimmer land borders, a faint grid), with the pins of `pins.json`. Options, all optional: `rotate=6` (degrees a second it turns; `0` stands still), `focus=LAT,LON` (the place it faces, e.g. `focus=59.91,10.75`; default `20,10`), `zoom=1` (0.5 to 8; above 1 it fills the cell and more), `pins=FILE` (default `pins.json` next to the profile). In Admin View the options are the source's address. `pins.json` is `{"pins": [{"name": "Oslo", "lat": 59.91, "lon": 10.75, "color": "red", "status": "alert"}]}`: `name`, `color` (red, orange, yellow, green, cyan, blue, purple, pink, white, gray or `#rrggbb`) and `status` (`ok`, `warn`, `alert`: a color when none is given, and an alert pulses harder) may be left out. A changed file is shown within a second or two; a broken one is logged and the pins already shown stay. The map is Natural Earth 1:110m (public domain), built into the program (`tools/globe-data.sh`), so it works offline.
- `["wonderwall:rss", URL, ...]`: news from one or more RSS or Atom feeds (`https://...` or `file://...`). In a low or narrow cell it is a ticker scrolling the headlines; in a bigger cell it is a carousel showing one story at a time (headline, summary, time) and sliding on every 9 seconds. Feeds refresh every 10 minutes; when a fetch fails the stories already shown stay up. Ubuntu fetches with `curl`, Windows with WinHTTP, macOS with NSURLSession.

Two cells with the same browser need separate profile directories (`--user-data-dir=` for Chrome/Edge, `--profile` for Firefox); WonderWall logs a warning otherwise. Put them under `{data}` (`"--user-data-dir={data}/web-1"`): WonderWall replaces it with the user's own folder (`~/.local/state/wonderwall` on Ubuntu, `~/Library/Application Support/WonderWall` on the Mac, `%LOCALAPPDATA%\WonderWall` on Windows). Not `/tmp` or `C:\ProgramData`: another user on the machine can create a profile folder there first and read or change what the browser keeps (cookies, sign-ins, extensions).

A feed's own logo is fetched only from the feed's site or domain, over https when the feed is https, and never from a `file://` address (unless the feed itself is a local file): the address comes from whoever serves the feed.

**TV and sound (macOS for now).** On the Mac a browser `--app=URL` cell is shown by WonderWall itself (WebKit). There:

- A video's fullscreen button fills its cell, not the screen; Esc (in the cell last clicked) or the button again leaves it.
- `--wonderwall-video-fullscreen` in the command makes the page's video fill the cell by itself, with the player around it, so the player's own controls stay: a cookie question is answered with its reject button, a live page's play button is pressed, and a player inside a frame of the page fills the cell too. The Mac catalog has TV news this way (NRK1, NRK2, Al Jazeera, Sky News, DW, Euronews, Bloomberg, CGTN, NHK World), each from its own live page. Chrome on Ubuntu and Windows ignores the flag.
- Every web cell starts muted and only one cell can be heard: a cell playing sound shows a speaker in its top left corner; click it to hear that cell (the others are muted), click again to mute it. The page cannot unmute itself.
- A cell a little off the shape of the video that fills it glides until it fits (the rows or columns move, the cell lights up, a note says so). The saved profile stays as it is: Admin View (F10) shows the fitted layout as an unsaved change for Save or Discard.
- A video goes on where it was when its page loads again: after a crash, with WonderWall started again, or with the source back in a cell later. Where each source's video is (not live streams, not videos under two minutes) is kept in `video-places.json` next to the profile, for 30 days.
- **Save** restarts only the cells whose source changed; the others keep running and only move, so a video is not interrupted.

**Applets** are web pages in `apps/<folder>/index.html` next to `settings.json`: new tools without building WonderWall again. One runs only once it is approved in Admin View (Edit sources, Type: Applet), which stores the folder's SHA-256 in the catalog; a changed folder does not run until it is approved again. It opens in the catalog's browser with its own profile per cell, its options and cell number as the page's query, no pop-ups, and no network unless its `app.json` asks for it. With `"network": "options"` it reaches only the hosts its source names: `apps/tv/` plays a live stream (HLS) this way, one approved applet for every channel (`tv src=https://...m3u8`; 19 news channels in the delivered catalogs), without the channel's web page, and Admin View tests the stream (format, resolution, hosts) while the source is edited. See [docs/applets.md](docs/applets.md) and `apps/example/`.

**The wall's typography**: one text size per wall, in the profile (`"textSize"`, `wonderwall config text-size PX|auto`; without it, from the screen's height), and from it three sizes only: display (2×), body and small (0.7×). The built-in tools' text uses them (the news, with each feed's own name and logo, or its site's icon when the logo is not a PNG; the labels of the clock and the countdown, whose digits keep their own shape), and applets get them as `wall.css`, linked into their page: classes such as `ww-display`, `ww-small` and `ww-ok`. An applet's `app.json` can wish for a shape and a number of lines (`"size"`); the wall fits those wishes together with its videos, gliding, as far as the grid allows. How far it goes is the wall's level (Admin View, or `config wall`): **Brick Wall** moves nothing, **Adaptive Wall** (the default) fits videos and applets that want one shape, **Shape Shifter** every wish. A video gets its shape first, whatever it costs the cells around it; applets get what is left, within three quarters (Adaptive) or half (Shape Shifter) of the other cells' size. Admin View frames the cells the wall fits in blue (light blue on a Brick Wall), and says which wish has no room.

## Build

The core and its tests need only CMake and a C++20 compiler, on Linux, Windows and macOS.
On Ubuntu with `libx11-dev`, and on Windows, the same build also produces the `wonderwall` shell:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

This is an optimised (Release) build; for debugging, add `-DCMAKE_BUILD_TYPE=Debug` to the first line. With Visual Studio, choose it when building: `cmake --build build --config Release`.

End-to-end tests per platform: see [Ubuntu](docs/platform-x11.md) and [Windows](docs/platform-windows.md).

## Delivery (USB stick)

`cmake --install build --prefix /path/to/WonderWall` makes one folder with the program, the profile, the app catalog, `logo.png`, the scramble pictures and text and a start script. The files come from [package/](package/README.md): put your own `logo.png` and `scramble-v1.png` .. `scramble-v3.png` in `package/common/`.

**Lite build** (`-DWONDERWALL_LITE=ON`): TV static is the only scramble look — no pictures, no crawl, in the program (Admin View, F9 keys, `config scramble`, `--send`) and in the folder, which is then about 2.6 MB instead of 9 MB. CI keeps both, as `wonderwall-<platform>` and `wonderwall-<platform>-lite`; Admin View and `--version` say "lite".

## Documentation

- [Applets: web pages as tools in the cells](docs/applets.md)
- [Remote administration over SSH (`wonderwall config`)](docs/remote-administration.md)
- [Security design: trust, inputs, controls, deployment, limits](docs/security.md)
- [Architecture](docs/architecture.md)
- [Requirements and platform constraints](docs/requirements-and-platform-constraints.md)

## Current milestone

Alpha: embed mode as the default on Windows, code signing, offline delivery on a USB stick, and testing on the target machines.
