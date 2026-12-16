# Remote administration (SSH)

Everything Admin View can do can also be done from a terminal on the wall
computer, for example over SSH. There are two parts:

- **`wonderwall config ...`** changes the layout and the apps. It edits the
  profile file with the same checks as Admin View's *Save* and writes it
  atomically. It needs no display and does not talk to the running
  WonderWall at all.
- **The running WonderWall** checks the profile, `settings.json` (and, on
  the Mac, `logo.png`) once a second. When one has changed and the profile is
  valid, it stops every cell and starts again with the new files, just as
  after *Save* in Admin View. A file that cannot be used is ignored and
  logged; the wall keeps running as it was.

Live actions (start, stop, scramble, quit) go to the running WonderWall through
its control channel. See the platform sections below.

## Configuration commands

Always give the same profile the wall runs with. The catalog is
`settings.json` next to it unless `--settings` says otherwise.

```sh
P=/path/to/profile.json
wonderwall --profile $P config show                     # layout map and the app in every cell
wonderwall --profile $P config apps                     # the catalog: IDs to use with set-app
wonderwall --profile $P config set-app 2 chrome-1       # cell 2 runs catalog app chrome-1
wonderwall --profile $P config set-app 2 none           # cell 2 has no app
wonderwall --profile $P config split 2 side-by-side     # or: stacked (short: h / v)
wonderwall --profile $P config merge 2 right            # or: down, or another cell number
wonderwall --profile $P config add-row 2                # new empty cells below cell 2
wonderwall --profile $P config add-column 2             # new empty cells right of cell 2
wonderwall --profile $P config delete 3                 # delete cell 3 and its app; a neighbour takes its place
wonderwall --profile $P config sizes columns 2,1        # relative sizes of all columns (or rows)
wonderwall --profile $P config borders on               # lines between the cells (off to remove)
wonderwall --profile $P config scramble 2 on            # mark cell 2: F9 and "scramble on" then cover only the marked cells (off to unmark)
wonderwall --profile $P config check                    # is the profile valid, as Save would see it?
wonderwall --profile $P config logo /path/to/our-logo.png  # the picture in empty cells (logo none: no picture)
wonderwall config help
```

`show` prints the grid as a map of cell numbers, for example

```
Grid: 2 rows x 2 columns  (row sizes 1 1, column sizes 1 1)

  1  2
  1  3

Cells:
  1  row 1, column 1, 2x1        Yr (chrome-3)
  2  row 1, column 2             (no app)
  3  row 2, column 2             NRK (chrome-2)
```

Every change prints what it did and the new map. Exit codes: `0` done,
`1` refused (nothing written; the reason is on stderr), `2` wrong usage.

Rules are the same as in Admin View:

- Only apps in the catalog can be chosen.
- Two cells cannot run the same browser profile (`--user-data-dir`). To
  move an app from one cell to another, set the old cell to `none` first.
- If the profile file is broken, `show` says so and shows what the wall
  actually runs (the last good profile); the next change replaces the
  broken file.

## Live control

| Platform | How |
|---|---|
| Ubuntu and macOS | `wonderwall --profile P --send "stop 2"` works from any terminal, also over SSH: the line is left in `P.commands` and WonderWall runs it within a second. Tests also use `echo "stop 2" > /tmp/ww` (the `--control` FIFO). Status: `cat /tmp/ww.status` |
| Windows | `wonderwall --profile P --send "stop 2"`. In an SSH session the wall's desktop cannot be reached directly, so the command is left in `P.commands` and WonderWall runs it within a second. Status: the `--status` file |

Commands: `start N`, `stop N`, `restart N`, `scramble on|off|toggle [static|v1 .. v4] [cells|screen]` (the look: TV static, your own pictures `scramble-v1.png` .. `scramble-v3.png` next to the profile, or v4: the text crawl of `scramble-v4.txt`; one look over the whole screen; the last one chosen stays until WonderWall restarts; without `cells` or `screen`, the cells marked with `config scramble CELL on` or "Scramble this cell" in Admin View are covered if there are any, otherwise the whole screen; `cells`: only the marked cells; `screen`: always the whole screen; `stoy` is an old name), `status` (writes the status file now), `quit`. Start and stop act on what runs now and are not saved: the next start of WonderWall, or Save, starts every cell again.
