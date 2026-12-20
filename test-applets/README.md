# Test applets

Applets for testing WonderWall's applet support by hand. They are not
installed. This folder is a wall of its own: `apps/` with the applets, a
catalog per platform that approves them (`settings-linux.json`,
`settings-windows.json`, `settings-macos.json`) and a profile with nine of
them on a 3 x 3 wall. From the repository, after a build:

```sh
./build/wonderwall --profile test-applets/profile.json --settings test-applets/settings-linux.json
```

(on Windows `settings-windows.json`, on macOS `settings-macos.json`; the
catalogs use Chrome there, Chromium on Linux). Other applets go in cells with
F10, or `config set-app CELL test-hoyformat`. The broken ones are in the
catalog without a hash, so Admin View shows why each is refused.

Each catalog also has everything the installed one for its platform has
(`package/<platform>/settings.json`: web pages, TV, feeds, the clock and the
other tools), so applets can be tested next to them. When the package
catalog changes, copy its apps in again: the test entries are the ones with
an id that starts with `test-`. `logo.png` is the package's logo: cells with
no app show it, as on an installed wall.

`core_tests` reads this folder too: the good ones must be accepted with the
wishes below, the broken ones refused, and the hashes in the catalogs must
match the folders. Change an applet, and its `sha256` must change with it
(Admin View shows the new hash; `.gitattributes` keeps git from changing
line endings, which would change it too).

| Folder | What it tests | What you should see |
|---|---|---|
| `kvadrat` | `size.aspect` 1:1 | The cell glides to a square, with a note at the bottom; the page says "ønsket form" |
| `vidformat` | `size.aspect` 2.39:1 | A wide, low cell |
| `hoyformat` | `size.aspect` 9:16 | A portrait cell |
| `spenn` | `size.aspect` range 4:3 to 16:9 | On an Adaptive Wall (the default) it moves nothing, only a blue frame when the cell is outside the range; as Shape Shifter (`config wall shapeshifter`) the cell glides into the range |
| `linjer` | `size.minLines` 40, body text | In a small cell the note says how many lines there is room for; the page says the same in its corner |
| `overskrift` | `size.minLines` 6, display text | As `linjer`, with text twice the size |
| `typografi` | All of wall.css | Three sizes, two weights, figures, dim, accent and status colors; the CSS variables and `textSize` at the bottom |
| `uten-klasser` | wall.css styles nothing on its own | An ordinary white web page; "urørt, riktig" |
| `canvas` | `textSize` in the query | Canvas text the same size as the HTML text beside it |
| `nett-av` | `network: false` | Every line green: fetch, picture, websocket and new window blocked |
| `nett-paa` | `network: true` | fetch, picture and websocket get through; a new window is still blocked |
| `feil-storrelse` | Unknown `size` field | Refused in Admin View with a clear problem |
| `feil-format` | `aspect` 10:1 (outside 0.2 to 5) | Refused |
| `reservert` | Its own `__wonderwall__` folder | Refused (a red page means its own wall.css got through) |

The wall's level decides how much moves: try the same wall as Brick Wall,
Adaptive Wall and Shape Shifter (the button beside Borders in Admin View, or
`config wall brick|adaptive|shapeshifter`).

Ideas for combinations: `kvadrat` and `vidformat` side by side (the wishes
pull against each other and should share what is off), an applet next to a
video, and the same wall with `config text-size 40` to see `linjer` lose
room. Note: `config` commands write to `profile.json` here; `git checkout
test-applets/profile.json` puts it back.
