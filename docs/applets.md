# Applets

An applet is a web page that WonderWall shows in a cell: a folder under
`apps/`, next to `settings.json` (the app catalog), with an `index.html`. New tools for the wall
are made as applets, so changing one does not mean building WonderWall for
three platforms again.

```
WonderWall/
  profile.json
  settings.json
  apps/
    example/
      index.html     the page (required)
      app.json       what WonderWall should know about it (optional)
      ...            anything the page loads: .js, .css, pictures, data
```

## Where apps/ is

Next to `settings.json`, the allowlist, not next to the profile: where the
catalog is locked down, the applets are too.

| Started with | `profile.json`, `wonderwall.log` (the layout; Admin View saves it) | `settings.json` and `apps/` (the catalog and the applets: the allowlist) |
|---|---|---|
| `start.sh` / `start.cmd`, or `wonderwall --profile …` (a folder on disk or a USB stick; Windows, Mac, Ubuntu) | the WonderWall folder | the WonderWall folder (`--settings` elsewhere: next to that file) |
| The Ubuntu login session (`sudo ./install.sh`, then `session.sh`) | `~/.config/wonderwall/`, the user's own | `/opt/WonderWall/`, owned by root: the screen's user cannot change them |

With `--settings /some/where/settings.json`, it is `/some/where/apps/`.
`sudo ./install.sh` copies the delivered applets to `/opt/WonderWall/apps/`
(each replaces the one of its name; applets added there stay), owned by root
and only readable for others. To add one there: `sudo cp -R myapplet
/opt/WonderWall/apps/`, then approve it. Approving writes `settings.json`, so
in the session that is done as root, by editing the file (see below), or by
running Admin View from a folder copy.

## An applet is an ordinary web page

Nothing in an applet has to know about WonderWall. It is developed and tested
in any browser: open `index.html`, add `?cell=1&zoom=2` to the address to see
what WonderWall would pass it. An applet can live in a repository of its own
and be copied into `apps/`; WonderWall's side of the contract is all on this
page.

## app.json

All fields are optional. Anything else in the file is refused (the applet
shows as broken in Admin View), so a typo is noticed rather than ignored.

| Field | Type | Meaning |
|---|---|---|
| `name` | text, ≤ 200 | The name in Admin View when it is approved (default: the folder's name) |
| `group` | text, ≤ 200 | Its tab in the app list, when Admin View's group field is left empty |
| `description` | text, ≤ 1000 | What it does |
| `network` | true, false or `"options"` | `true`: may reach the whole network. `"options"`: only the hosts its catalog entry names in its options (below). Default false: no network at all |
| `size` | object | What the applet would like for its cell (below) |

### size: a wish, not an order

```json
"size": { "aspect": "16:9", "minLines": 12, "text": "body" }
```

| Field | Meaning |
|---|---|
| `aspect` | The cell's shape it would like: one (`"16:9"`, `"2.39:1"`, `"1.5"`) or a range (`["4:3", "16:9"]`: any shape between is as good) |
| `minLines` | The fewest lines of text it is still readable with, 1 to 200 |
| `text` | The text level those lines are in: `display`, `body` (default) or `small` |

Nothing here is in pixels: how big text must be depends on the screen and
the room, so it is the wall's (the profile's text size, below). An applet
that needs 12 lines of body text needs a bigger cell on a wall that is read
from far away, without knowing anything about the screen.

How far the wall goes is the wall's level (the layout's `"wall"`; Admin
View's button beside Borders, or `config wall`):

| Level | What moves the grid lines |
|---|---|
| Brick Wall (`brick`) | Nothing: the lines stay where they were put |
| Adaptive Wall (`adaptive`, the default) | Videos, and applets that want one shape. A range says the applet can live with more than one, so it moves nothing. Cells without a wish keep three quarters of their size |
| Shape Shifter (`shapeshifter`) | Every wish, ranges too. Cells without a wish keep half their size |

When the wall fits, a moment after the cells start, the wishes are fitted
together with every video, as far as the grid allows; the cells glide there
and a note at the bottom of the wall says what happened and that **F10,
then Save** keeps it. A video gets its shape first, even when the cells
around it must give more than their share; the applets get what is left:
one that wants one shape counts more than one with a range, and the note
says which wish got no room. In Admin View a cell the wall fits has a blue
frame (with the shape, when it has no room), a running one green, one with
a problem red; on a Brick Wall a wish is light blue: there, nothing moves
by itself, and the buttons 16:9, 4:3, 1:1 and 1:2 give the selected cell a
shape at once. Where a cell has fewer lines than
`minLines`, the note says so (“Cell 3 has room for 8 lines; 'Globus' would
like 12.”); lines never move for it.

## What the page gets

- **The wall's stylesheet**, linked first in `<head>` (so the applet's own
  CSS comes after it and wins). It styles nothing on its own: the applet
  uses its classes where it wants the wall's look:

  | Class | |
  |---|---|
  | `ww-wall` | on `<body>`: the wall's background, text color and body text |
  | `ww-display`, `ww-body`, `ww-small` | the three text sizes: headings and key figures, ordinary text, status and labels |
  | `ww-strong` | the second (and last) weight |
  | `ww-figure` | the wall's fixed-width font, for figures and codes |
  | `ww-dim`, `ww-accent` | quiet text; the one accent |
  | `ww-ok`, `ww-warn`, `ww-fail` | status colors, the same in every cell |

  and the same as CSS variables (`--ww-display`, `--ww-body`, `--ww-small`,
  `--ww-font`, `--ww-font-figures`, `--ww-ok`, ...). `docs/wall.css` is the
  stylesheet for a 1080 px wall: copy it next to your page to develop with,
  but WonderWall does not need it in the folder (and does not use it there).
  The rules behind it: no more than three sizes, one family for text and one
  for figures, two weights, and colors that mean the same everywhere.
- **The wall's text size**, also as `textSize` in the query, for drawing on
  a canvas.

- **Its cell**: the browser window fills the cell; the page should fill the
  window (`html, body { height: 100% }`) and follow `resize`.
- **Its options, its cell number and its source's name**, as the page's query:
  the catalog entry `{"name": "Globus", "command": ["wonderwall:applet", "globe",
  "zoom=2", "focus=59.9,10.7"]}` in cell 3 opens
  `index.html?zoom=2&focus=59.9,10.7&cell=3&textSize=27&source=Globus`. Options are set in Admin View
  (Edit sources: the folder, then `key=value` words).
- **Its own browser profile per cell**: `localStorage` and IndexedDB survive a
  restart of the cell, and two cells running the same applet do not share them.

## What the page does not get

- **No network**, unless `app.json` has `"network": true`: the browser is
  started with every address going to a closed port. Admin View says when an
  applet asks for the network.
- **Only its own hosts** with `"network": "options"`: the host of every
  http(s) address among the catalog entry's options (`src=https://cdn.example/live.m3u8`)
  and the names in `hosts=a.example,*.cdn.example` go straight; everything
  else goes to the closed port, as without network. One approved applet can
  so serve many sources, each with only its own hosts (the TV applet below).
  Only plain names with a dot count: no IP addresses, no `localhost`, no
  address with a user name, and `*.` only before two or more labels. Admin
  View says which hosts a source reaches.
- **No other local files**: the page loads its own files with `<script src>`,
  `<link>` and `<img>`, but the browser refuses `fetch()` and XMLHttpRequest of
  `file://` addresses. Put data in a `.js` file (`const pins = [...]`).
- **No pop-up windows**: `window.open` and new windows are blocked, so nothing
  can cover the wall.
- **No other cells**: applets in different cells do not share storage or
  channels. Talking between cells may come later as a deliberate, described
  feature.
- **Nothing of WonderWall**: the page runs in the browser's sandbox, in a
  process of its own; it cannot reach WonderWall, its files or its settings.

## Approval: an applet in apps/ does not run by being there

The catalog in `settings.json` is the allowlist, and an applet is in it only
once it is approved:

1. Put the folder in `apps/`.
2. Admin View → **Edit sources** (beside the Application heading) says which applets in `apps/` are new.
   **+ New source**, **Type: Applet**, write the folder's name (and any
   options), **Approve new source**. For a source that is in the catalog but
   not approved yet, choose it: its button says **Approve**. Edit sources
   needs `"allowCatalogEdit": true` in `settings.json`.
3. Put it in a cell as any other app, and **Save**. **Done** (in the editor,
   or beside the Application heading) ends Edit sources.

An approval works at once: cells that already use the source start again
with it (when nothing else in Admin View is unsaved; otherwise the next
**Save** does it).

Approving stores the folder's SHA-256 (every file's path, size and bytes) in
the catalog entry:

```json
{ "id": "example-applet", "name": "Example applet", "group": "Applets",
  "command": ["wonderwall:applet", "example"],
  "sha256": "3f1c…" }
```

When a cell starts, WonderWall hashes the folder again. If anything was
changed, added or removed since the approval, the cell does not start and
says why; Admin View shows "changed since it was approved", and **Approve**
lets the new version run. So a file put into `apps/` cannot change
what an approved applet does without someone approving it again.

What is approved is the folder's code. When several sources use the same
folder (one player, many channels), approving a new version for one of them
approves it for every other source that had approved the folder before, and
Admin View says so. A source that was never approved stays unapproved.

The delivered applets are approved in the delivered `settings.json`, exactly
as delivered (a test keeps the hashes right).

Edit sources is there only with `"allowCatalogEdit": true` in `settings.json`
(the default is `false`): without it applets can only be approved by writing
the entry (and its hash) into the file.
`apps/` lies next to `settings.json` and should be as locked down as it:
`install.sh` installs both owned by root.

## The wall's text size

One number, in the profile: `"textSize": 28` (pixels of body text), set with
`wonderwall config text-size 28` (or `auto`). Without it, it comes from the
screen: about 40 lines of body text from top to bottom (27 px on a 1080 px
screen). Display text is twice it, small text 0.7 times. The built-in tools
use the same sizes for their text (the news, the labels of the clock and the
countdown); the clock's and the countdown's digits are graphics and keep
their own size.

## How it runs

WonderWall reads the applet's folder once, checks its hash, and writes a
copy next to the cell's browser profile (`…-applet-ID-cellN/WonderWall-applet/
HASH-tSIZE/`) with `wall.css` in `__wonderwall__/` and linked in
`index.html`. The copy is what runs, so nothing can be swapped in after the
check (and it lies in the user's own folder when the catalog uses `{data}`
for browser profiles, as the delivered catalogs do). The command: the browser and flags of the catalog's first web page
(so there must be one), `--app=file:///…/index.html?…`, its own
`--user-data-dir` for the cell
(`…-applet-ID-cellN`), `--block-new-web-contents`, and without network
`--proxy-server=127.0.0.1:9 --proxy-bypass-list=<-loopback>
--host-resolver-rules="MAP * ~NOTFOUND"
--force-webrtc-ip-handling-policy=disable_non_proxied_udp` (WebRTC may not
send UDP past the proxy). With `"network": "options"` the same flags,
with the hosts added: `--proxy-bypass-list=<-loopback>;HOST;...` and
`--host-resolver-rules="MAP * ~NOTFOUND, EXCLUDE HOST, ..."`. It is supervised, placed and
restarted like any other app.

On macOS the page runs in WonderWall's own web view instead; without
network, every http(s) and ws(s) load is blocked there by WebKit content
rules, and with `"network": "options"` every load but to the hosts (a rule
per scheme: WebKit's rules know no `a|b`). The rules cover the video
player's own loads too: a stream that sends the player to a host it was not
given does not play.

Limits: at most 2000 files, 64 MB and 8 folder levels per applet; files
named `.DS_Store`, `Thumbs.db` and `desktop.ini` are not part of it, and a
folder `__wonderwall__` is WonderWall's (an applet with one is refused).

## TV: live streams without the web page around them

`apps/tv/` (in the package) plays a live stream (HLS, `.m3u8`) or a video file
in a `<video>`, nothing else: no channel web page with its scripts, ads and
trackers, and a network that reaches only the stream's own hosts
(`"network": "options"`). The cell's browser plays HLS itself (Safari's
engine on the Mac, Chrome and Edge elsewhere), so there is no player library.

One approved applet serves every channel. Each channel is a source of its
own in the catalog, with the stream in its options:

```json
{ "id": "tv-dw", "name": "DW News", "group": "TV",
  "command": ["wonderwall:applet", "tv",
              "src=https://dwamdstream102.akamaized.net/hls/live/2015525/dwstream102/index.m3u8"],
  "sha256": "…" }
```

| Option | |
|---|---|
| `src=` | The stream or video (required) |
| `name=` | Shown in the cell and its bar (default: the source's name in the catalog) |
| `hosts=` | Other hosts the stream sends the player to, comma-separated (`*.cdn.example` for every name under it) |

Add a channel in Admin View: Edit sources, + New source, Type: Applet,
`tv src=https://...` (and `hosts=...` if the test asks for it), Approve
new source. A value can hold a space (`name=France 24`): a word without `=`
goes on the option before it.

The delivered catalogs have 19 news channels under **TV**, not approved
yet: DW News, France 24 (English and French), Al Jazeera English,
TRT World, BFM TV, TV5Monde Info, Tagesschau, Bloomberg TV, Newsmax, Cheddar
News, NTD News (and UK), Arirang TV, Россия 24 (SD and HD), RBC TV, MIR 24
and TASS. Each played from Norway when it was added (December 2026); stream
addresses change, and Admin View's test says when one has. Approve one, and
each of the others once: later versions of the player are then approved for
all of them at once. The Mac catalog also has channels as web pages under
TV. Where a tab mixes kinds, the app list tags each source quietly at its
right: **web** (a web page), **stream** (the TV applet), **applet**. It is a
hint, not a choice: people choose the channel.

In the cell: the video fills it and keeps its shape (the applet wishes for
16:9); the browser's own controls are not shown, so the cell looks the same
on every wall. While the stream is not playing, the channel's name and why
are shown in the wall's text and colors. A stream that fails, ends or stands
still for 15 seconds is loaded again after 2, 4, 8 ... 60 seconds.

While the mouse moves over the cell, a bar along its bottom shows the
channel, its kind (**stream**) and the controls, in Admin View's look:
**Reload**, and **Sound on/off** where WonderWall has no sound button of its
own for the cell (on the Mac the one in the cell's corner decides what is
heard, so the bar leaves it out). Three seconds after the mouse stops, the
bar and the pointer go. When the browser does not let a page start with
sound, it starts muted and the bar stays up with **Sound off** until it is
clicked.

**Admin View tests the stream** in the source editor, a second after its
address stops changing: it fetches the playlist (and, for a master playlist,
the variant a wall will play: the best one in H.264) and says

- what it is: `Stream: 1280x720, H.264 High 3.1 + AAC-LC, live.`;
- whether every wall plays it: H.264 (up to High) with AAC or MP3 does.
  H.265, AV1, AC-3 and the like depend on the browser and the machine, so
  they are reported as a problem;
- if it is encrypted with DRM (SAMPLE-AES), which a wall cannot play;
- which hosts the playlists send the player to that the source does not let
  it reach, with the `hosts=` to add;
- why it cannot be reached (`HTTP 400` and the like). Stream addresses
  change; the test shows it before the wall does.

The test reads only playlists (`.m3u8`), never a video file, through the same
fetching as the news feeds. Redirects are followed there but are not checked
against `hosts=`: a stream whose address redirects to another host needs that
host in `hosts=` too.

## A browser per cell

Each applet is a browser of its own: typically 100–200 MB of memory. Light
things that run everywhere (the clock, the countdown) stay built in; applets
are for the rest.

## Later

- Each cell's CPU and memory in Admin View, and limits that restart or stop
  an applet that uses too much.
- A refresh interval per cell (pages and applets), or none.
- Talking between cells, if a real need for it appears.

See `apps/example/` in the package.
