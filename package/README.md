# The delivery folder

Everything WonderWall reads at run time lives here. `cmake --install` puts it
next to the program in one folder, ready for a USB stick:

```sh
cmake --install build --prefix /Volumes/USB/WonderWall                   # macOS / Linux
cmake --install build --config Release --prefix E:\WonderWall            # Windows
```

CI does the same: the `wonderwall-linux-*` and `wonderwall-windows-x64`
artifacts of a run are this folder.

| Folder | What | Goes to |
|---|---|---|
| `common/` | `logo.png` (empty cells), `scramble-v1.png`, `scramble-v2.png`, `scramble-v3.png` (scramble looks, optional), `scramble-v4.txt` (the text of the crawl), `README.txt` | every platform |
| `linux/` | `profile.json`, `settings.json` (Chromium), `start.sh`, `install.sh` (sudo: program in `/opt/WonderWall` and a "WonderWall" login session), `session.sh` (that session: layout and log in `~/.config/wonderwall`), `uninstall.sh` (sudo: takes both away again) | Ubuntu |
| `windows/` | `profile.json`, `settings.json` (Chrome), `settings-edge.json` (the same apps in Edge, used by `start.cmd` when Chrome is missing), `start.cmd` | Windows |
| `macos/` | `profile.json`, `settings.json` (Chrome) | the development Mac |

To change what is delivered, change the files here and build again: put your
own pictures in `common/` with exactly those names (PNG). A missing
`scramble-vN.png` gives a built-in broken screen; a missing `logo.png` plain cells.
