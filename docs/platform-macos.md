# macOS: development platform

On the Mac, WonderWall is for development and for trying out Admin View.
WonderWall draws a full-screen *wall* and shows the cells on it:

- **Web cells** (a browser with `--app=URL`): WonderWall shows the page
  itself with WebKit, inside the wall, with no window and no frame. Chrome
  is not started on the Mac; on Ubuntu and Windows the same entry runs real
  Chrome. Links that would open a new window load in the cell. A video's
  fullscreen button fills the cell, not the screen (Esc leaves it).
  With `--wonderwall-video-fullscreen` in the command, the video fills the
  cell by itself once it plays, also a player inside a frame of the page;
  the player around the video fills it with the video, so its own controls
  stay. A
  cookie question is answered with its reject button, and a live page's play
  button ("Se direkte" on tv.nrk.no) is pressed. Leaving fullscreen keeps it
  out until the page loads again. Chrome on Ubuntu and Windows ignores the
  flag.
- **Video place:** a video goes on where it was when its page loads again
  (a crash, WonderWall started again, the source back in a cell later). It is
  kept by the source's address and the video's length in
  `video-places.json` next to the profile, for 30 days; live streams and
  videos under two minutes are not kept.
- **Sound:** every web cell starts muted, and only one cell can be heard. A
  cell whose page plays sound shows a speaker in its top left corner
  (players keep their controls at the bottom):
  click it to hear that cell (the others are muted), click again to mute it.
  The page cannot unmute itself. Other programs and Ubuntu/Windows are not
  covered yet.
- **Cells fit their video:** when a web cell plays a video that fills it
  (fullscreen in the cell, or `--wonderwall-video-fullscreen`) and the cell
  is off the video's shape (more than 3 %), the rows or columns glide
  until it fits, the cell lights up and a note at the bottom of the wall says
  so. The shape must be seen twice, two seconds apart (not a short ad). All
  video cells are fitted together, since cells in a row share its height and
  cells in a column its width: the rows, the columns or both move, whichever
  is simplest, and where not all can fit (two videos corner to corner on a
  16:10 screen) they share what is off. A video already counted changes
  nothing again, so the cells settle. A standing (9:16) video
  far off its cell is taken for an ad and not counted. The saved profile is not changed: Admin View (F10) shows the fitted
  layout as an unsaved change, Save keeps it, Discard goes back.
- **Other programs** run as their own apps. Their windows are held in their
  cells on top of the wall, but keep the macOS frame and title bar: macOS
  does not let one app take over another app's windows.

When every cell with an app is a web cell, the wall covers the whole screen
and the menu bar and Dock are hidden while WonderWall is active. When
WonderWall starts or becomes active, other apps are hidden (Cmd+Tab brings
one back; `--keep-other-apps` turns this off).

Admin View opens in a normal window when the profile has no apps or could
not be used; otherwise press **Cmd+,**.

Cells without an app show `logo.png` from the profile's folder, centred
(`package/common/logo.png` is a placeholder; PNG with transparency works best). Replace the file and the wall
picks up the new logo within a second.

Layout and apps can also be changed from a terminal, e.g. over SSH:
`wonderwall --profile ~/wonderwall-test/profile.json config show`; see
[remote administration](remote-administration.md).

## Build and run

Requires the Xcode Command Line Tools (`xcode-select --install`) and CMake
(`brew install cmake`, or the CMake app).

```sh
git clone -b development https://github.com/smedsrud/wonderwall.git
cd wonderwall
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure      # core tests
mkdir -p ~/wonderwall-test && cp package/macos/* package/common/* ~/wonderwall-test/   # profile, catalog, pictures
./build/wonderwall --profile ~/wonderwall-test/profile.json --control /tmp/ww
```

`profile.json` and `settings.json` are copied out of the repository, because
Admin View saves over the profile.

### A CI build

Every build on GitHub Actions keeps `wonderwall-macos-arm64` (Apple silicon):
`WonderWall-macos-arm64.tar.gz` with the program, profile, catalog and
pictures. It is not signed yet, so macOS stops it after download until the
quarantine is removed:

```sh
tar -xzf WonderWall-macos-arm64.tar.gz
xattr -dr com.apple.quarantine WonderWall
./WonderWall/wonderwall --profile ./WonderWall/profile.json
```

## Using Admin View

| Action | How |
|---|---|
| Select a cell | Click it, or use the arrow keys |
| Resize | Drag a grid line. It snaps to 1/2, 1/3, 2/3, 1/4, 3/4 of the screen and to where a cell beside it is 16:9 (a blue line says which); hold Shift to place it freely. *16:9*, *4:3*, *1:1* and *1:2* change the rows (or columns) so the selected cell has that shape |
| Split, merge, add row/column, delete cell, borders, scramble per cell | Buttons in the side panel |
| Choose an app | Click it in the *Application* list (from `settings.json`); with groups in the catalog, a tab per group above the list. A long list scrolls with the mouse wheel or two fingers on the trackpad |
| Start / stop a cell | *Start* / *Stop* |
| Save | *Save*: writes the profile and restarts the cells whose source changed (the others keep running and move to the new layout); Admin View stays open |
| Leave | *Close*, Esc or the window's close button (asks once if unsaved). WonderWall keeps running with the apps; **Cmd+,** (or the Dock icon) opens Admin View again, **Cmd+Q** or *Quit WonderWall* (pressed twice) quits and stops all apps |
| Scramble the whole screen | **F9** or **Ctrl+Option+Cmd+9**, whatever the cells are set to; then 0 .. 4 pick the look (0 static, 1 .. 3 the pictures, 4 the text crawl); the menu *WonderWall > Scramble on/off* (Cmd+Shift+S); from a terminal `wonderwall --profile P --send "scramble on v2"` |
| Scramble single cells | Admin View: select the cell, **Scramble** until it shows the look (off, static, v1 .. v4), **Save**; from a terminal `wonderwall --profile P config scramble 2 v4`. Covered all the time, above the app and below Admin View |
| **Admin View during scramble** | **F10** or **Ctrl+Option+Cmd+0**, anywhere. While scrambled Admin View first asks: Enter opens it, Esc keeps the screen scrambled; closing Admin View returns to the mode it was opened in. F9 unscrambles |

F9/F10 are global hotkeys; on a MacBook they need the fn key unless *Use F1,
F2, etc. keys as standard function keys* is on, which is why Ctrl+Option+Cmd+9
and +0 do the same without fn.

When every cell is drawn by WonderWall itself (web pages, clock, news),
WonderWall uses the whole screen and hides the Dock. The menu bar is hidden
too (move the pointer to the top edge to see it), except on a MacBook with a
camera notch: there the menu bar stays in the strip beside the notch and the
cells start below it, so nothing is hidden behind the camera.

## Moving app windows into cells

WonderWall starts the apps in every case. To move their windows into the
cells it needs the Accessibility permission: *System Settings > Privacy &
Security > Accessibility*, then allow the terminal you start WonderWall from
(Terminal or iTerm). The status file `/tmp/ww.status` shows
`accessibility granted` or `missing`.

Mac apps are given by their bundle, e.g. `"command": ["/System/Applications/Notes.app"]`,
and start through Launch Services as a new instance per cell; anything after
the bundle is passed to the app as arguments. Plain programs (a path without
`.app`) are run directly.

## A browser in a cell

Chrome with `--app=URL` gives a browser window without tabs or address bar
on Ubuntu and Windows, and a frameless web cell on the Mac (above). Each
cell needs its own `--user-data-dir`, otherwise the second window opens in
the first Chrome (Admin View refuses to save that):

```json
{"id": "chrome-1", "name": "Browser 1",
 "command": ["/Applications/Google Chrome.app", "--user-data-dir={data}/chrome-1",
             "--no-first-run", "--no-default-browser-check", "--app=https://www.nrk.no"]}
```

An entry may have a `"group"` (e.g. `"TV"`): Admin View lists the apps by
group.

Firefox works the same way with `--profile DIR --no-remote` (the folder must
exist). Safari cannot run several independent instances, so it is not
suitable for more than one cell.

## When a cell shows "failed"

Select the cell in Admin View: the side panel shows the reason, for example
`failed: crash loop: exited unexpectedly` (the app quit five times within a
minute). The terminal that started WonderWall logs every start and exit.

## Status and control

```sh
cat /tmp/ww.status            # profile, settings, scramble, Admin View, every cell
wonderwall --profile P --send "stop 2"   # start N, stop N, restart N, scramble on|off|toggle [LOOK], quit
echo "stop 2" > /tmp/ww       # the same, when started with --control /tmp/ww
```
