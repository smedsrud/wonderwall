# macOS: development platform

On the Mac, WonderWall is for development and for trying out Admin View. It
is not a kiosk here: Admin View opens in a normal window at start.

## Build and run

Requires the Xcode Command Line Tools (`xcode-select --install`) and CMake
(`brew install cmake`, or the CMake app).

```sh
git clone -b development https://github.com/smedsrud/wonderwall.git
cd wonderwall
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure      # core tests
cp -R examples/macos ~/wonderwall-test           # a profile and an app catalog
./build/wonderwall --profile ~/wonderwall-test/profile.json --control /tmp/ww
```

`profile.json` and `settings.json` are copied out of the repository, because
Admin View saves over the profile.

## Using Admin View

| Action | How |
|---|---|
| Select a cell | Click it, or use the arrow keys |
| Resize | Drag a grid line |
| Split, merge, add row/column | Buttons in the side panel |
| Choose an app | Click it in the *Application* list (from `settings.json`) |
| Start / stop a cell | *Start* / *Stop* |
| Save | *Save*: writes the profile, stops the apps and restarts with the new layout |
| Leave | *Close*, Esc or the window's close button (asks once if unsaved) |
| STOY (privacy mask) | F9 toggles it; `echo "stoy on" > /tmp/ww` from a terminal |

On a MacBook, F9/F10 may need the fn key.

## Moving app windows into cells

WonderWall starts the apps in every case. To move their windows into the
cells it needs the Accessibility permission: *System Settings > Privacy &
Security > Accessibility*, then allow the terminal you start WonderWall from
(Terminal or iTerm). The status file `/tmp/ww.status` shows
`accessibility granted` or `missing`.

Apps are started by their executable inside the `.app` bundle (see
`examples/macos/settings.json`), so WonderWall knows their process. Apps that
only start through Launch Services may not work this way yet.

## Status and control

```sh
cat /tmp/ww.status            # profile, settings, STOY, Admin View, every cell
echo "stop 2" > /tmp/ww       # start N, stop N, restart N, stoy on|off, quit
```
